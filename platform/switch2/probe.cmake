# Audio, DX11 clear/readback/presentation and teardown, without game data.
add_executable(wrc4_dx11_probe EXCLUDE_FROM_ALL
    platform/switch/dxvk_test_main.cpp platform/switch/dxvk_checks.cpp
    platform/switch/dxvk_preflight.cpp)
target_include_directories(wrc4_dx11_probe PRIVATE "${CMAKE_SOURCE_DIR}/runtime/include")
target_link_libraries(wrc4_dx11_probe PRIVATE dxvk_d3d9 SDL3::SDL3 OpenAL::OpenAL)
nx_generate_nacp(wrc4_dx11_probe.nacp NAME "WRC 4 Switch 2 GPU test"
    AUTHOR "WRC4Recomp" VERSION "0.1.0")
nx_create_nro(wrc4_dx11_probe NACP wrc4_dx11_probe.nacp)
