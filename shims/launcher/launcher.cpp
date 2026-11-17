// WRC4 Steam LauncherDialogDLL.dll SHA-256:
// 45c5c932925c5192426f7cad9cc974e942af23edef59b792983ffe1223535dce
// Original base 0x10000000, registered/lifted base 0x20000000.
//
// The real export supports a built-in noninteractive path:
// - original 0x1000E1B0 calls the original configuration initializer;
// - 0x1000E1B9 tests its first bool argument;
// - true skips only DoModal at 0x1000E1CC, entering the normal success path;
// - 0x1000E1E4 marks initialized, and 0x1000E1EB copies actual settings;
// - failures still reach the original return (normally result 2).
// WRC4.exe 0x00401811 pushes its existing app+0x1F0 pointer, 0x00401812
// pushes false, and 0x0040181A removes both arguments after the call.
// This export is cdecl: original 0x1000E22E is RET, without an immediate.
//
// Keep real DLL startup, config loading, validation, settings copy and return
// value. Only select the export's existing path without the Windows modal UI.
#include "recomp/x86.h"
#include "display_config.h"

extern "C" void f_2000E150_orig(X86* cpu);
extern "C" void f_2000E150(X86* cpu) {
    shim::launcher::initialize_display_config(cpu);
    const uint32_t argument = cpu->esp + 4;
    const uint32_t saved = rd32(argument);
    wr32(argument, 1);
    f_2000E150_orig(cpu);
    wr32(argument, saved);
}
