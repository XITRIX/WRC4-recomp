// Capabilities of the virtual display DC returned by the SDL-backed user32 shim.
#include "../shim.h"
#include "../../platform/platform.h"
using namespace shim;
namespace gdi { bool is_dc(uint32_t); }
STDCALL(gdi32, GetDeviceCaps, 2) {
    if (!gdi::is_dc(a[0])) { set_last_error(ERROR_INVALID_HANDLE); return 0; }
    int width=0,height=0; platform::display_size(&width,&height);
    switch (a[1]) {
        case 0: return 0x0400; // NT-compatible display driver interface.
        case 2: return 1;      // DT_RASDISPLAY.
        // This virtual DC uses the 96-DPI Win32 logical coordinate space.
        case 4: return uint32_t(width*254/960);
        case 6: return uint32_t(height*254/960);
        case 8: case 118: return uint32_t(width);
        case 10: case 117: return uint32_t(height);
        case 12: return 32;
        case 14: return 1;
        case 24: return 0xFFFFFFFFu; // True color, no palette.
        case 40: case 42: case 44: return 1;
        case 88: case 90: return 96;
        case 108: return 24;
        case 116: {
            const auto& modes=platform::display_modes();
            return modes.empty()?0:modes.back().refresh;
        }
        default: return 0; // Unsupported GDI drawing/printing capabilities.
    }
}

STDCALL(user32, GetWindowDC, 1) {
    // Drawing is not advertised by these DCs; nonclient/client metadata share
    // the same real logical display context and ReleaseDC lifetime.
    const auto get_dc=resolve_export("user32.dll","GetDC",0);
    if(!get_dc){set_last_error(ERROR_NOT_SUPPORTED);return 0;}
    return rt::invoke(c,get_dc,{a[0]},true);
}
