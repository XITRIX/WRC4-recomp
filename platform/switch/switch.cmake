# Nintendo Switch homebrew executable (included from the top-level CMakeLists
# when WRC4_SWITCH): wrc4.elf, packaged as wrc4.nro. Primary renderer:
# D3D9 -> DXVK -> NVK. WRC4_SWITCH_DXVK=OFF retains D3D9/deko3d.
if(WRC4_SWITCH_DXVK)
  add_executable(wrc4 platform/sdl/sdl_main.cpp platform/switch/switch_platform.cpp
    platform/switch/dxvk_checks.cpp platform/switch/dxvk_preflight.cpp
    platform/switch/dxvk_watchdog.cpp)
  target_compile_definitions(wrc4 PRIVATE WRC4_SWITCH_DXVK=1)
  target_compile_definitions(wrc4_shims PRIVATE WRC4_SWITCH_DXVK=1)
else()
add_executable(wrc4 platform/sdl/sdl_main.cpp platform/switch/switch_platform.cpp
  shims/d3d9/deko/gpu.cpp shims/d3d9/deko/submission.cpp shims/d3d9/deko/resources.cpp shims/d3d9/deko/shaders.cpp
  shims/d3d9/deko/fixed_function.cpp shims/d3d9/deko/stateblock.cpp shims/d3d9/deko/device.cpp shims/d3d9/deko/d3d9.cpp)
target_compile_options(wrc4 PRIVATE -Wall -Wno-unused-parameter)
# Match the conformance runner's driver validation while the backend is being
# brought up. Otherwise invalid calls and channel errors lose their details.
option(WRC4_DEKO_VALIDATION "Validate Switch renderer API calls" ON)
if(WRC4_DEKO_VALIDATION)
  target_link_libraries(wrc4 PRIVATE deko3dd)
else()
  target_link_libraries(wrc4 PRIVATE deko3d)
endif()
target_link_options(wrc4 PRIVATE "LINKER:--wrap=nvGpuChannelAppendEntry" "LINKER:--wrap=nvGpuChannelKickoff")
endif()
# GNU ld reads each archive once: the runtime uses the lifted code's function
# table and the lifted code calls the runtime, so they are searched as a group.
# CMake knows RESCAN only on platforms it recognises; devkitA64's ld is GNU ld.
set(CMAKE_CXX_LINK_GROUP_USING_RESCAN "LINKER:--start-group" "LINKER:--end-group")
set(CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED TRUE)
target_link_libraries(wrc4 PRIVATE wrc4_shims "$<LINK_GROUP:RESCAN,wrc4_gen,recomp_runtime>" dxvk_d3d9 SDL3::SDL3)

set(WRC4_VERSION "0.1.0" CACHE STRING "NRO version")
if(WRC4_SWITCH_DXVK)
  if(WRC4_SWITCH2)
    set(_nro_name "WRC 4 Switch 2")
  else()
    set(_nro_name "WRC 4")
  endif()
else()
  set(_nro_name "WRC 4 DX9 fallback")
endif()
nx_generate_nacp(wrc4.nacp NAME "${_nro_name}" AUTHOR "WRC4Recomp" VERSION "${WRC4_VERSION}")
# The icon is the game's own wrc4.ico (game data, not committed) as the 256x256
# JPEG elf2nro takes, converted with macOS sips; libnx's default icon otherwise.
set(_nro_icon)
find_program(WRC4_SIPS sips NO_CMAKE_FIND_ROOT_PATH)
if(WRC4_SIPS AND EXISTS "${WRC4_GAME_DIR}/wrc4.ico")
  execute_process(COMMAND "${WRC4_SIPS}" -s format jpeg -z 256 256 "${WRC4_GAME_DIR}/wrc4.ico"
    --out "${CMAKE_BINARY_DIR}/wrc4-icon.jpg" OUTPUT_QUIET ERROR_QUIET)
endif()
if(EXISTS "${CMAKE_BINARY_DIR}/wrc4-icon.jpg")
  set(_nro_icon ICON "${CMAKE_BINARY_DIR}/wrc4-icon.jpg")
endif()
nx_create_nro(wrc4 NACP wrc4.nacp ${_nro_icon})
