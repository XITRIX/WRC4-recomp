cmake_minimum_required(VERSION 3.20)
project(wrc4_volume_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(volume_capabilities test_volumes.cpp
  ${ROOT}/shims/kernel32/volume.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(volume_capabilities PRIVATE ${ROOT}/runtime/include)
target_compile_features(volume_capabilities PRIVATE cxx_std_17)
target_compile_options(volume_capabilities PRIVATE -UNDEBUG)
target_link_libraries(volume_capabilities PRIVATE Threads::Threads)
add_test(NAME volume_capabilities COMMAND volume_capabilities)
set_tests_properties(volume_capabilities PROPERTIES TIMEOUT 15)
