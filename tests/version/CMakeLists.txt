cmake_minimum_required(VERSION 3.20)
project(wrc4_version_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(version_metadata test_version.cpp
  ${ROOT}/shims/version/version.cpp ${ROOT}/shims/core.cpp ${ROOT}/shims/vfs.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/thread.cpp ${ROOT}/runtime/src/loader.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(version_metadata PRIVATE ${ROOT}/runtime/include)
target_compile_features(version_metadata PRIVATE cxx_std_17)
target_compile_options(version_metadata PRIVATE -UNDEBUG)
target_link_libraries(version_metadata PRIVATE Threads::Threads)
add_test(NAME version_metadata COMMAND version_metadata)
set_tests_properties(version_metadata PROPERTIES TIMEOUT 20)
