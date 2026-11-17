// Regression boundary: the hook must call the original and propagate failure.
#include "recomp/x86.h"
#include <cassert>
#include <initializer_list>
#include <cstdio>
uint8_t memory[1024]{};
extern "C" { uint8_t* recomp_mem=memory; void f_2000E150(X86*); }
unsigned calls=0;
uint32_t result=0;
namespace shim::launcher { void initialize_display_config(X86*) {} }
extern "C" void f_2000E150_orig(X86* cpu) {
    ++calls;
    assert(rd32(cpu->esp)==0x12345678);
    assert(rd32(cpu->esp+4)==1);
    assert(rd32(cpu->esp+8)==0xDEADBEEF); // Second argument remains the game's object.
    cpu->eax=result;
    cpu->esp+=4; // Real cdecl export consumes only the return address.
}
int main(){
    X86 cpu{};
    for (uint32_t original : {0u,0xAA123400u,1u}) {
        for(uint32_t value : {1u,2u,0u}) {
            cpu.esp=64;wr32(64,0x12345678);wr32(68,original);wr32(72,0xDEADBEEF);
            result=value;f_2000E150(&cpu);
            assert(cpu.eax==value && cpu.esp==68);
            assert(rd32(68)==original && rd32(72)==0xDEADBEEF);
        }
    }
    assert(calls==9);
    puts("PASS: launcher hook calls original, preserves cdecl arguments/stack and propagates success/failure");
}
