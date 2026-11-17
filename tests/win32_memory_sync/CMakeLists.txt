cmake_minimum_required(VERSION 3.20)
project(wrc4_win32_memory_sync_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(win32_memory_sync test_memory_sync.cpp
  ${ROOT}/shims/kernel32/memory.cpp ${ROOT}/shims/kernel32/sync.cpp
  ${ROOT}/shims/core.cpp ${ROOT}/runtime/src/memory.cpp
  ${ROOT}/runtime/src/heap.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(win32_memory_sync PRIVATE ${ROOT}/runtime/include)
target_compile_features(win32_memory_sync PRIVATE cxx_std_20)
target_compile_options(win32_memory_sync PRIVATE -UNDEBUG)
target_link_libraries(win32_memory_sync PRIVATE Threads::Threads)
add_test(NAME win32_memory_sync COMMAND win32_memory_sync)
set_tests_properties(win32_memory_sync PROPERTIES TIMEOUT 15)
