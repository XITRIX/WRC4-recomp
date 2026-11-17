cmake_minimum_required(VERSION 3.20)
project(wrc4_win32_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(win32_modules test_module_apis.cpp
  ${ROOT}/shims/kernel32/process.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(win32_modules PRIVATE ${ROOT}/runtime/include)
target_compile_features(win32_modules PRIVATE cxx_std_17)
target_compile_options(win32_modules PRIVATE -UNDEBUG)
target_link_libraries(win32_modules PRIVATE Threads::Threads)
add_test(NAME win32_module_apis COMMAND win32_modules)
set_tests_properties(win32_module_apis PROPERTIES TIMEOUT 15)
