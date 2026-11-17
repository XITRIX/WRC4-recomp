cmake_minimum_required(VERSION 3.25)
project(WRC4Recomp LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
  set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
  set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
endif()

set(WRC4_GAME_DIR "${CMAKE_SOURCE_DIR}/WRC 4"
    CACHE PATH "Folder containing WRC4.exe and the game data")

# The lifter is a host tool. When cross-compiling (iOS/tvOS/visionOS/Switch) it is
# built by a separate host preset and its output in generated/ is consumed.
option(WRC4_BUILD_TOOLS "Build the host-side recompiler" ON)

include(FetchContent)

if(WRC4_BUILD_TOOLS)
  add_subdirectory(tools/recomp)
endif()

# CI prepares the recompiler without configuring any target graphics/audio SDK.
option(WRC4_TOOLS_ONLY "Configure only host-side tools" OFF)
if(WRC4_TOOLS_ONLY)
  if(NOT WRC4_BUILD_TOOLS)
    message(FATAL_ERROR "WRC4_TOOLS_ONLY requires WRC4_BUILD_TOOLS")
  endif()
  return()
endif()

# Lifter differential tests against Unicorn (fetched unless a system copy is found).
option(WRC4_BUILD_TESTS "Build the lifter differential tests" OFF)
if(WRC4_BUILD_TESTS AND WRC4_BUILD_TOOLS)
  enable_testing()
  add_subdirectory(tests/lifter)
  add_subdirectory(tests/runtime)
endif()

# Third-party libraries: built from pinned sources as static libraries, the
# same way on every platform (tools/scripts/build_deps.sh, build_graphics.sh).
# Each platform's inputs live in build/<component>/<platform>:
# macos, iphoneos, iphonesimulator, switch. Nothing is taken from the host system
# (on Switch, devkitPro's libnx and portlibs are the platform SDK).
if(NINTENDO_SWITCH)
  set(WRC4_SWITCH ON)
  if(NINTENDO_SWITCH2)
    set(WRC4_SWITCH2 ON)
    set(WRC4_PLATFORM switch2)
  else()
    set(WRC4_PLATFORM switch)
  endif()
elseif(ANDROID)
  message(FATAL_ERROR "WRC4 targets macOS, iOS, Switch and Switch 2")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(WRC4_IOS ON)
  if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
    set(WRC4_PLATFORM iphonesimulator)
  else()
    set(WRC4_PLATFORM iphoneos)
  endif()
elseif(APPLE)
  set(WRC4_PLATFORM macos)
else()
  message(FATAL_ERROR "Unsupported platform: Apple (macOS, iOS), Nintendo Switch and Nintendo Switch 2 are configured")
endif()
if(WRC4_SWITCH)
  option(WRC4_SWITCH_DXVK "Primary Switch D3D9/DXVK renderer on native NVK (OFF: D3D9/deko3d fallback)" ON)
endif()
set(_deps_platform "${WRC4_PLATFORM}")
if(WRC4_SWITCH_DXVK AND NOT WRC4_SWITCH2)
  set(_deps_platform "switch-nvk")
endif()
set(WRC4_DEPS_DIR "${CMAKE_SOURCE_DIR}/build/deps/${_deps_platform}" CACHE PATH "build_deps.sh output prefix")
set(WRC4_FFMPEG_DIR "${WRC4_DEPS_DIR}" CACHE PATH "Static FFmpeg prefix (may overlay the other platform dependencies)")
set(WRC4_FAUDIO_DIR "${WRC4_DEPS_DIR}" CACHE PATH "Static SDL3 FAudio/FACT prefix")
set(SDL3_DIR "${WRC4_DEPS_DIR}/lib/cmake/SDL3")
set(OpenAL_DIR "${WRC4_DEPS_DIR}/lib/cmake/OpenAL")
set(ENV{PKG_CONFIG_LIBDIR} "${WRC4_DEPS_DIR}/lib/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "${WRC4_FFMPEG_DIR}/lib/pkgconfig")
if(WRC4_SWITCH)
  if(WRC4_SWITCH_DXVK AND NOT WRC4_SWITCH2)
    set(WRC4_NVK_SDK "${CMAKE_SOURCE_DIR}/build/nvk-sdk/root/opt/devkitpro" CACHE PATH "Isolated NVK SDK")
    # The shared devkitA64 toolchain resolves its own installation path. Its
    # linker specs must instead see the matching isolated libnx linker script.
    set(DEVKITPRO "${WRC4_NVK_SDK}")
  endif()
  # devkitPro's pkg-config wrapper only sees its portlibs: use the host's
  # pkg-config on our libraries, with the portlibs after them.
  find_program(WRC4_HOST_PKG_CONFIG pkg-config NO_CMAKE_FIND_ROOT_PATH REQUIRED)
  set(PKG_CONFIG_EXECUTABLE "${WRC4_HOST_PKG_CONFIG}" CACHE FILEPATH "" FORCE)
  if(WRC4_SWITCH2)
    set(ENV{PKG_CONFIG_LIBDIR} "${WRC4_DEPS_DIR}/lib/pkgconfig:${DEVKITPRO}/portlibs/switch2/lib/pkgconfig:${DEVKITPRO}/portlibs/switch/lib/pkgconfig")
    if(NOT WRC4_SWITCH_DXVK)
      message(FATAL_ERROR "Switch 2 requires DXVK/OunceVK; the Switch 1 deko3d backend is not a Switch 2 target")
    endif()
  else()
    set(ENV{PKG_CONFIG_LIBDIR} "${WRC4_DEPS_DIR}/lib/pkgconfig:${DEVKITPRO}/portlibs/switch/lib/pkgconfig")
  endif()
  # libnx's switch.specs reads DEVKITPRO when linking; a build started without
  # it in the environment (the preset sets it for configure only) still links.
  set(CMAKE_C_LINKER_LAUNCHER ${CMAKE_COMMAND} -E env "DEVKITPRO=${DEVKITPRO}")
  set(CMAKE_CXX_LINKER_LAUNCHER ${CMAKE_COMMAND} -E env "DEVKITPRO=${DEVKITPRO}")
endif()

find_package(Threads REQUIRED)  # static OpenAL Soft links Threads::Threads
find_package(SDL3 REQUIRED CONFIG)
find_package(OpenAL REQUIRED CONFIG)
if(NOT WRC4_ANDROID AND NOT TARGET SDL3::SDL3-static)
  message(FATAL_ERROR "SDL3 in ${WRC4_DEPS_DIR} is not the static build: run tools/scripts/build_deps.sh ${WRC4_PLATFORM}")
endif()

# Graphics: DXVK native d3d9 on MoltenVK, both static (build_graphics.sh).
# DXVK finds vkGetInstanceProcAddr and SDL's functions in the process.
set(WRC4_DXVK_DIR "${CMAKE_SOURCE_DIR}/build/src/dxvk" CACHE PATH "Patched DXVK sources")  # patched copy (prepare_sources.sh)
if(WRC4_SWITCH)
  if(WRC4_SWITCH2)
    include(platform/switch2/graphics.cmake)
  elseif(WRC4_SWITCH_DXVK)
    set(WRC4_NVK_SDK "${CMAKE_SOURCE_DIR}/build/nvk-sdk/root/opt/devkitpro" CACHE PATH "Isolated NVK SDK")
    set(WRC4_DXVK_DIR "${CMAKE_SOURCE_DIR}/build/src/dxvk-switch")
    set(WRC4_DXVK_SWITCH_ARCHIVE "${CMAKE_SOURCE_DIR}/build/dxvk/switch-dx11/libdxvk_switch.a" CACHE FILEPATH "Native Switch DXVK archive")
    add_library(dxvk_d3d9 STATIC IMPORTED)
    set_target_properties(dxvk_d3d9 PROPERTIES
      IMPORTED_LOCATION "${WRC4_DXVK_SWITCH_ARCHIVE}"
      INTERFACE_INCLUDE_DIRECTORIES "${WRC4_DXVK_DIR}/include/native/directx;${WRC4_DXVK_DIR}/include/native/windows")
    add_library(switch_nvk STATIC IMPORTED)
    set_target_properties(switch_nvk PROPERTIES
      IMPORTED_LOCATION "${CMAKE_SOURCE_DIR}/build/nvk-sdk/libvulkan_wrc4.a"
      INTERFACE_INCLUDE_DIRECTORIES "${WRC4_NVK_SDK}/portlibs/switch/include"
      INTERFACE_LINK_LIBRARIES "expat;zstd;z;nx")
    # SDL's static package also requests a target/library named "vulkan".
    # Resolve it to the same private archive, never a second unrenamed -lvulkan.
    add_library(vulkan ALIAS switch_nvk)
    set_property(TARGET dxvk_d3d9 APPEND PROPERTY INTERFACE_LINK_LIBRARIES switch_nvk)
    set(WRC4_HAVE_DXVK_D3D11 ON)
  else()
  # Switch, Gate 0 (headless boot): the D3D9 bridge compiles against DXVK's
  # headers only; platform/switch provides a Direct3DCreate9 that stops there.
  add_library(dxvk_d3d9 INTERFACE)
  target_include_directories(dxvk_d3d9 INTERFACE
    "${WRC4_DXVK_DIR}/include/native/directx" "${WRC4_DXVK_DIR}/include/native/windows")
  endif()
  set(WRC4_HAVE_DXMT OFF)
elseif(WRC4_ANDROID)
  set(WRC4_DXVK_DIR "${CMAKE_SOURCE_DIR}/build/src/dxvk-android")
  add_library(dxvk_d3d9 STATIC IMPORTED)
  set_target_properties(dxvk_d3d9 PROPERTIES
    IMPORTED_LOCATION "${CMAKE_SOURCE_DIR}/build/dxvk/android-arm64/libdxvk_android.a"
    INTERFACE_INCLUDE_DIRECTORIES "${WRC4_DXVK_DIR}/include/native/directx;${WRC4_DXVK_DIR}/include/native/windows"
    INTERFACE_LINK_LIBRARIES "wrc4_driver;dl;log")
  set(WRC4_HAVE_DXVK_D3D11 ON)
  set(WRC4_HAVE_DXMT OFF)
else()
set(WRC4_DXVK_BUILD_DIR "${CMAKE_SOURCE_DIR}/build/dxvk/${WRC4_PLATFORM}" CACHE PATH "DXVK meson build directory")
set(WRC4_MOLTENVK_LIB_DIR "${CMAKE_SOURCE_DIR}/build/moltenvk/${WRC4_PLATFORM}/lib" CACHE PATH "Folder with libMoltenVK.a")
add_library(dxvk_d3d9 STATIC IMPORTED)
set_target_properties(dxvk_d3d9 PROPERTIES
  IMPORTED_LOCATION "${WRC4_DXVK_BUILD_DIR}/libdxvk_d3d9.a"
  INTERFACE_INCLUDE_DIRECTORIES "${WRC4_DXVK_DIR}/include/native/directx;${WRC4_DXVK_DIR}/include/native/windows")
add_library(moltenvk STATIC IMPORTED)
set_target_properties(moltenvk PROPERTIES IMPORTED_LOCATION "${WRC4_MOLTENVK_LIB_DIR}/libMoltenVK.a")
set(_mvk_frameworks Metal QuartzCore IOSurface Foundation CoreGraphics)
if(WRC4_IOS)
  list(APPEND _mvk_frameworks UIKit)
else()
  list(APPEND _mvk_frameworks AppKit IOKit)
endif()
foreach(fw ${_mvk_frameworks})
  set_property(TARGET moltenvk APPEND PROPERTY INTERFACE_LINK_LIBRARIES "-framework ${fw}")
endforeach()
set_property(TARGET dxvk_d3d9 APPEND PROPERTY INTERFACE_LINK_LIBRARIES moltenvk)

# DX11 renderer: DXMT (D3D11 -> Metal), one libdxmt-native image per platform
# (build_llvm.sh, build_dxmt.sh). LGPL, so it stays a separate dynamic library
# (an embedded framework in the app); optional until the DX11 path is the default.
set(WRC4_DXMT_SRC_DIR "${CMAKE_SOURCE_DIR}/build/src/dxmt")  # patched copy (prepare_sources.sh)
set(WRC4_DXMT_DIR "${CMAKE_SOURCE_DIR}/build/dxmt/${WRC4_PLATFORM}" CACHE PATH "DXMT install prefix")
if(WRC4_IOS)
  set(_dxmt_image "${WRC4_DXMT_DIR}/dxmt.framework/dxmt")  # embedded in the app (Frameworks/)
else()
  set(_dxmt_image "${WRC4_DXMT_DIR}/lib/libdxmt-native.dylib")
endif()
if(EXISTS "${_dxmt_image}")
  add_library(dxmt SHARED IMPORTED)
  set_target_properties(dxmt PROPERTIES
    IMPORTED_LOCATION "${_dxmt_image}"
    INTERFACE_INCLUDE_DIRECTORIES "${WRC4_DXMT_SRC_DIR}/include/native/directx;${WRC4_DXMT_SRC_DIR}/include/native/windows")
  set(WRC4_HAVE_DXMT ON)
else()
  message(STATUS "DXMT not built for ${WRC4_PLATFORM} (tools/scripts/build_dxmt.sh): DX11 renderer disabled")
  set(WRC4_HAVE_DXMT OFF)
endif()
endif()  # not WRC4_SWITCH

add_subdirectory(runtime)
# The supplied WRC4 engine uses D3D9. Retained DX11 sources are not part of
# this target, and Dirt2's game-specific DX11 behavior must not be enabled.
set(WRC4_HAVE_DXMT OFF)
set(WRC4_HAVE_DXVK_D3D11 OFF)
add_subdirectory(shims)

option(WRC4_BUILD_WINE_D3D9_TESTS "Build native upstream Wine D3D9 test runner" OFF)
if(WRC4_BUILD_WINE_D3D9_TESTS)
  add_subdirectory(tests/d3d9_wine)
endif()

# The Switch 2 graphics diagnostic has no dependency on lifted game code.
if(WRC4_SWITCH2)
  include(platform/switch2/probe.cmake)
elseif(WRC4_SWITCH_DXVK)
  include(platform/switch/probe.cmake)
endif()

# Recompiled game: built from the lifter output when it exists.
set(WRC4_GENERATED_DIR "${CMAKE_SOURCE_DIR}/generated" CACHE PATH "Lifter output directory")
if(EXISTS "${WRC4_GENERATED_DIR}/sources.txt")
  file(STRINGS "${WRC4_GENERATED_DIR}/sources.txt" _gen)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${WRC4_GENERATED_DIR}/sources.txt")
  list(TRANSFORM _gen PREPEND "${WRC4_GENERATED_DIR}/")
  set(WRC4_SWITCH_GENERATED_ARCHIVE "" CACHE FILEPATH "Reuse an already built Switch lifted-code archive")
  set(WRC4_GENERATED_ARCHIVE "" CACHE FILEPATH "Explicit generated archive for host-only iteration; caller validates source compatibility")
  set(_prebuilt_generated "${WRC4_GENERATED_ARCHIVE}")
  if(WRC4_SWITCH AND NOT _prebuilt_generated)
    set(_prebuilt_generated "${WRC4_SWITCH_GENERATED_ARCHIVE}")
  endif()
  if(_prebuilt_generated)
    if(NOT EXISTS "${_prebuilt_generated}")
      message(FATAL_ERROR "Missing prebuilt lifted-code archive")
    endif()
    add_library(wrc4_gen STATIC IMPORTED)
    set_target_properties(wrc4_gen PROPERTIES IMPORTED_LOCATION "${_prebuilt_generated}")
  else()
  add_library(wrc4_gen STATIC ${_gen})
  target_include_directories(wrc4_gen PRIVATE "${WRC4_GENERATED_DIR}/src")
  target_link_libraries(wrc4_gen PUBLIC recomp_runtime)
  # Generated code is machine-written: silence warnings, keep -O2 even in debug.
  set(WRC4_GENERATED_OPT_LEVEL "2" CACHE STRING "Generated C optimization level (0 for startup debugging)")
  target_compile_options(wrc4_gen PRIVATE -w -O${WRC4_GENERATED_OPT_LEVEL} -fno-strict-aliasing)
  # x86 memory ordering for the lifted code (acquire loads / release stores).
  option(WRC4_TSO "Emulate x86 TSO memory ordering in lifted code" ON)
  # Debug: guest write-watch hooks (RECOMP_WATCH=addr[,len] at run time).
  option(WRC4_WATCH "Compile guest write-watch hooks into lifted code" OFF)
  if(WRC4_WATCH)
    target_compile_definitions(wrc4_gen PRIVATE RECOMP_WATCH=1)
  endif()
  if(WRC4_TSO)
    target_compile_definitions(wrc4_gen PRIVATE RECOMP_TSO=1)
  endif()
  option(WRC4_INLINE_GUEST_MEMORY "Inline guest memory operations (CPU experiment)" OFF)
  if(WRC4_INLINE_GUEST_MEMORY)
    target_compile_definitions(wrc4_gen PRIVATE RECOMP_INLINE_GUEST_MEMORY=1)
  endif()
  endif()

  if(WRC4_SWITCH)
    include(platform/switch/switch.cmake)
  elseif(WRC4_ANDROID)
    include(platform/android/android.cmake)
  else()
  if(WRC4_IOS)
    # App bundle; signing with entitlements is done by tools/scripts/package_ios.sh.
    set(WRC4_BUNDLE_ID "com.daniilvinogradov.wrc4recomp" CACHE STRING "iOS bundle identifier")
    add_executable(wrc4 MACOSX_BUNDLE platform/sdl/sdl_main.cpp platform/apple/text_prompt.mm platform/apple/cloud_saves.mm platform/apple/metalfx.mm)
    set_target_properties(wrc4 PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/platform/apple/Info.plist.in"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${WRC4_BUNDLE_ID}")
    # Optional local icon; never requires a game asset to build the app.
    if(EXISTS "${WRC4_GAME_DIR}/wrc4.ico")
    add_custom_command(TARGET wrc4 POST_BUILD
      COMMAND "${CMAKE_SOURCE_DIR}/tools/scripts/ios_app_icon.sh" "${WRC4_GAME_DIR}/wrc4.ico"
        $<TARGET_BUNDLE_DIR:wrc4> ${WRC4_PLATFORM} "${CMAKE_CURRENT_BINARY_DIR}/app-icon"
      VERBATIM)
    endif()
  else()
    add_executable(wrc4 platform/sdl/sdl_main.cpp platform/apple/text_prompt.mm platform/apple/cloud_saves.mm platform/apple/metalfx.mm)
  endif()
  # Looked up in the process at run time, so the linker must keep them: Vulkan's
  # entry points (DXVK, SDL) and the SDL functions DXVK's SDL3 WSI resolves
  # (build/src/dxvk/src/wsi/sdl3/wsi_platform_sdl3.cpp).
  foreach(sym vkGetInstanceProcAddr vkGetDeviceProcAddr
      SDL_GetClosestFullscreenDisplayMode SDL_GetCurrentDisplayMode SDL_GetDesktopDisplayMode SDL_GetDisplayBounds
      SDL_GetDisplayForWindow SDL_GetDisplayUsableBounds SDL_GetDisplays SDL_GetError SDL_GetFullscreenDisplayModes
      SDL_GetWindowFlags SDL_GetWindowSizeInPixels SDL_InitSubSystem SDL_IsMainThread SDL_QuitSubSystem
      SDL_RunOnMainThread SDL_SetWindowFullscreen SDL_SetWindowFullscreenMode SDL_SetWindowPosition SDL_SetWindowSize
      SDL_Vulkan_CreateSurface SDL_Vulkan_GetInstanceExtensions SDL_Vulkan_LoadLibrary SDL_free)
    target_link_options(wrc4 PRIVATE "-Wl,-u,_${sym}")
  endforeach()
  set_source_files_properties(platform/apple/text_prompt.mm platform/apple/cloud_saves.mm platform/apple/metalfx.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(wrc4 PRIVATE "-framework CloudKit" "-framework Security" "-weak_framework MetalFX")
  target_include_directories(wrc4 PRIVATE "${WRC4_MOLTENVK_LIB_DIR}/../include")
  target_link_libraries(wrc4 PRIVATE wrc4_shims wrc4_gen recomp_runtime dxvk_d3d9 SDL3::SDL3)
  if(WRC4_HAVE_DXMT)
    # Object libraries' objects do not pass through other object libraries.
    target_link_libraries(wrc4 PRIVATE wrc4_shims_d3d11)
    if(NOT WRC4_IOS)
      # WRC4.app/Contents/Frameworks/libdxmt-native.dylib (package_macos.sh).
      target_link_options(wrc4 PRIVATE "-Wl,-rpath,@executable_path/../Frameworks")
    endif()
    # DX11 (DXMT) is the default renderer on Apple platforms (WRC4_RENDERER=dx9 for DXVK).
    # WRC4 uses Direct3D 9; keep that renderer as the default.
    if(WRC4_IOS)
      # dxmt.framework ships in the app.
      target_link_options(wrc4 PRIVATE "-Wl,-rpath,@executable_path/Frameworks")
      set_target_properties(wrc4 PROPERTIES SKIP_BUILD_RPATH ON)  # no build-tree paths in the app
      add_custom_command(TARGET wrc4 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_DIR:wrc4>/Frameworks
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${WRC4_DXMT_DIR}/dxmt.framework"
          $<TARGET_BUNDLE_DIR:wrc4>/Frameworks/dxmt.framework
        VERBATIM)
    endif()
  endif()
  # Community gamepad mappings, loaded from next to the executable at startup.
  add_custom_command(TARGET wrc4 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL_GameControllerDB/gamecontrollerdb.txt $<TARGET_FILE_DIR:wrc4>)
  # Shipped pipeline warm-up data (game-derived, never committed): DXVK's shader
  # cache and the merged pipeline list from tools/scripts/merge_pipelines.py.
  set(WRC4_PIPELINE_DATA_DIR "${CMAKE_SOURCE_DIR}/build/pipelines" CACHE PATH
    "Folder with wrc4.dxvk.bin, wrc4.dxvk.lut and wrc4.pipelines to ship")
  # DX11 path (DXMT): wrc4.dxmt-pipelines and dxmt/shaders_*.db from
  # tools/scripts/merge_dxmt_pipelines.py.
  foreach(f wrc4.dxvk.bin wrc4.dxvk.lut wrc4.pipelines wrc4.dxmt-pipelines)
    if(EXISTS "${WRC4_PIPELINE_DATA_DIR}/${f}")
      add_custom_command(TARGET wrc4 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WRC4_PIPELINE_DATA_DIR}/${f}" $<TARGET_FILE_DIR:wrc4>)
    endif()
  endforeach()
  if(IS_DIRECTORY "${WRC4_PIPELINE_DATA_DIR}/dxmt")
    add_custom_command(TARGET wrc4 POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${WRC4_PIPELINE_DATA_DIR}/dxmt" $<TARGET_FILE_DIR:wrc4>/dxmt)
  endif()
  endif()  # Apple
else()
  message(STATUS "generated/sources.txt not found: run 'recomp lift' to enable the wrc4 target")
endif()
