# Import shims. An OBJECT library so every shim is linked and overrides the
# generated weak stubs (a static archive would only pull referenced members).
add_library(wrc4_shims OBJECT
  core.cpp
  gdi32/caps.cpp
  gdi32/objects.cpp
  version/version.cpp
  resources/resources.cpp
  msvcrt/msvcrt.cpp
  steam/offline.cpp
  launcher/launcher.cpp
  launcher/display_config.cpp
  launcher/graphics_settings.cpp
  game/text_dialog.cpp
  game/name_limits.cpp
  game/skinning.cpp
  game/effect_parameter.cpp
  d3dx9/math.cpp
  d3dx9/effect_matrix.cpp
  vfs.cpp
  kernel32/sync.cpp
  kernel32/memory.cpp
  kernel32/file.cpp
  kernel32/volume.cpp
  kernel32/profile.cpp
  shlwapi/path.cpp
  shell32/fileops.cpp
  kernel32/actctx.cpp
  kernel32/process.cpp
  kernel32/locale.cpp
  user32/user32.cpp
  user32/images.cpp
  comctl32/controls.cpp
  msxml/msxml.cpp
  oleaut32/automation.cpp
  ../third_party/pugixml/src/pugixml.cpp
  misc/misc.cpp
  xlive/xlive.cpp
  ws2_32/ws2_32.cpp
  ws2_32/iphlpapi.cpp
  d3d9/bridge.cpp
  d3d11/reflect.cpp
  audio/dsound.cpp
  audio/x3daudio.cpp
  audio/native_audio.cpp
  ../third_party/faudio/F3DAudio.c
  input/dinput8.cpp
  input/text_input.cpp
  input/xinput.cpp
  d3dx9/d3dx9.cpp
  video/bink.cpp
  video/bink_decoder.cpp
  video/directshow.cpp
  video/wmv_decoder.cpp
  audio/openal.cpp
  audio/vorbisfile.cpp)
# Touch controls are absent from Switch and macOS binaries. Keep the implementation
# portable for other SDL targets, including future non-Apple desktop builds.
if(NOT WRC4_SWITCH AND NOT (APPLE AND NOT WRC4_IOS))
  set(WRC4_TOUCH_CONTROLLER ON)
  target_sources(wrc4_shims PRIVATE ../platform/sdl/virtual_controller.cpp)
  target_compile_definitions(wrc4_shims PUBLIC WRC4_TOUCH_CONTROLLER=1)
endif()

# Static libraries from build/deps/<platform> (build_deps.sh): link with their
# private dependencies.
find_package(PkgConfig REQUIRED)
pkg_check_modules(VORBISFILE REQUIRED vorbisfile)
pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libavutil libswscale libswresample)
# pkg-config's "-framework X" pairs arrive as two list items: rejoin them.
set(_deps_ldflags)
set(_pending_framework OFF)
foreach(flag ${VORBISFILE_STATIC_LDFLAGS} ${FFMPEG_STATIC_LDFLAGS})
  if(_pending_framework)
    list(APPEND _deps_ldflags "-framework ${flag}")
    set(_pending_framework OFF)
  elseif(flag STREQUAL "-framework")
    set(_pending_framework ON)
  else()
    list(APPEND _deps_ldflags "${flag}")
  endif()
endforeach()
list(TRANSFORM _deps_ldflags REPLACE "^-l(avformat|avcodec|avutil|swscale|swresample)$"
  "${WRC4_FFMPEG_DIR}/lib/lib\\1.a")
if(WRC4_SWITCH_DXVK)
  # The NVK SDK also ships a full FFmpeg build. Keep the game's existing
  # minimal codecs/audio archives instead of resolving -l through SDK paths.
  list(TRANSFORM _deps_ldflags REPLACE "^-l(vorbisfile|vorbis|ogg)$"
    "${WRC4_DEPS_DIR}/lib/lib\\1.a")
endif()
target_include_directories(wrc4_shims PUBLIC ${FFMPEG_STATIC_INCLUDE_DIRS} ${VORBISFILE_STATIC_INCLUDE_DIRS})
target_link_libraries(wrc4_shims PUBLIC recomp_runtime dxvk_d3d9 SDL3::SDL3 OpenAL::OpenAL ${_deps_ldflags})
find_package(FAudio CONFIG REQUIRED HINTS "${WRC4_FAUDIO_DIR}/lib/cmake/FAudio")
if(NOT TARGET FAudio::FAudio-static)
  message(FATAL_ERROR "WRC4 requires the static SDL3 FAudio/FACT backend; run third_party/faudio/build_backend.sh")
endif()
target_link_libraries(wrc4_shims PUBLIC FAudio::FAudio-static)
target_compile_options(wrc4_shims PRIVATE -Wall -Wno-unused-parameter -Wno-unused-function)
if(APPLE)
  target_link_libraries(wrc4_shims PUBLIC "-framework CoreText" "-framework CoreGraphics" "-framework CoreFoundation")
endif()

# The D3D11/DXGI bridge compiles against DXMT's headers only: DXVK's include
# path has its own d3d11.h, and both declare IUnknown.
if(WRC4_HAVE_DXMT OR WRC4_HAVE_DXVK_D3D11)
  add_library(wrc4_shims_d3d11 OBJECT d3d11/bridge.cpp)
  if(WRC4_SWITCH_DXVK)
    target_sources(wrc4_shims_d3d11 PRIVATE d3d11/shader_preload.cpp)
  endif()
  target_compile_definitions(wrc4_shims_d3d11 PRIVATE NOMINMAX _WIN32_WINNT=0xa00)
  target_include_directories(wrc4_shims_d3d11 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  if(WRC4_HAVE_DXVK_D3D11)
    target_compile_definitions(wrc4_shims_d3d11 PRIVATE WRC4_D3D11_DXVK=1)
    target_link_libraries(wrc4_shims_d3d11 PUBLIC recomp_runtime dxvk_d3d9)
  else()
    target_link_libraries(wrc4_shims_d3d11 PUBLIC recomp_runtime dxmt)
  endif()
  # touch_d3d11.h includes SDL types even when the overlay is disabled.
  target_link_libraries(wrc4_shims_d3d11 PRIVATE SDL3::SDL3)
  target_compile_options(wrc4_shims_d3d11 PRIVATE -Wall -Wno-unused-parameter -Wno-unused-function)
endif()

if(WRC4_TOUCH_CONTROLLER AND TARGET wrc4_shims_d3d11)
  target_compile_definitions(wrc4_shims_d3d11 PRIVATE WRC4_TOUCH_CONTROLLER=1)
  target_link_libraries(wrc4_shims_d3d11 PRIVATE SDL3::SDL3)
endif()
