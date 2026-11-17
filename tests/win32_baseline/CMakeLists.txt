cmake_minimum_required(VERSION 3.20)
project(wrc4_baseline_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(win32_baseline test_baseline.cpp com_factories_stub.cpp
  ${ROOT}/shims/core.cpp ${ROOT}/shims/vfs.cpp ${ROOT}/shims/misc/misc.cpp
  ${ROOT}/shims/kernel32/file.cpp ${ROOT}/shims/kernel32/locale.cpp ${ROOT}/shims/kernel32/process.cpp ${ROOT}/shims/shlwapi/path.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/thread.cpp ${ROOT}/runtime/src/loader.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(win32_baseline PRIVATE ${ROOT}/runtime/include)
target_compile_features(win32_baseline PRIVATE cxx_std_17)
target_compile_options(win32_baseline PRIVATE -UNDEBUG)
target_link_libraries(win32_baseline PRIVATE Threads::Threads)
add_test(NAME win32_baseline COMMAND win32_baseline)
set_tests_properties(win32_baseline PROPERTIES TIMEOUT 45)
