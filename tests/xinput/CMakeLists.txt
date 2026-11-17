cmake_minimum_required(VERSION 3.20)
project(wrc4_xinput_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
find_path(SDL3_INCLUDE_DIR SDL3/SDL.h HINTS "${ROOT}/build/deps/macos/include" REQUIRED)
add_executable(xinput_abi test_xinput.cpp
  ${ROOT}/shims/input/xinput.cpp ${ROOT}/shims/input/text_input.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(xinput_abi PRIVATE ${ROOT}/runtime/include ${SDL3_INCLUDE_DIR})
target_compile_features(xinput_abi PRIVATE cxx_std_20)
target_compile_options(xinput_abi PRIVATE -UNDEBUG)
target_link_libraries(xinput_abi PRIVATE Threads::Threads)
add_test(NAME xinput13_guest32_abi COMMAND xinput_abi)
set_tests_properties(xinput13_guest32_abi PROPERTIES TIMEOUT 15)
