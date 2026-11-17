# Standalone native SDK diagnostic, independent of lifted game sources.
set(WRC4_VERSION "0.1.0" CACHE STRING "NRO version")
# Small native probe, without the recompiled game's static data/constructors
# or custom exception handler. A CPU crash follows libnx/Atmosphere normally.
add_executable(wrc4_dx11_probe EXCLUDE_FROM_ALL
  platform/switch/dxvk_test_main.cpp platform/switch/dxvk_checks.cpp
  platform/switch/dxvk_preflight.cpp)
target_include_directories(wrc4_dx11_probe PRIVATE "${CMAKE_SOURCE_DIR}/runtime/include")
target_link_libraries(wrc4_dx11_probe PRIVATE dxvk_d3d9 SDL3::SDL3 OpenAL::OpenAL)
target_link_options(wrc4_dx11_probe PRIVATE "LINKER:--wrap=tmemCreate" "LINKER:--wrap=__libnx_aligned_alloc"
  "LINKER:--wrap=nvInitialize" "LINKER:--wrap=nvExit")
nx_generate_nacp(wrc4_dx11_probe.nacp NAME "WRC 4 GPU diagnostics" AUTHOR "WRC4Recomp" VERSION "${WRC4_VERSION}")
nx_create_nro(wrc4_dx11_probe NACP wrc4_dx11_probe.nacp)
