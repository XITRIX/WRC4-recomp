cmake_minimum_required(VERSION 3.20)
project(wrc4_common_control_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(common_control_capabilities test_controls.cpp
  ${ROOT}/shims/comctl32/controls.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(common_control_capabilities PRIVATE ${ROOT}/runtime/include)
target_compile_features(common_control_capabilities PRIVATE cxx_std_17)
target_compile_options(common_control_capabilities PRIVATE -UNDEBUG)
target_link_libraries(common_control_capabilities PRIVATE Threads::Threads)
add_test(NAME common_control_capabilities COMMAND common_control_capabilities)
set_tests_properties(common_control_capabilities PROPERTIES TIMEOUT 15)
