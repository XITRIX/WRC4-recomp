cmake_minimum_required(VERSION 3.20)
project(wrc4_actctx_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(activation_context test_actctx.cpp
  ${ROOT}/shims/kernel32/actctx.cpp ${ROOT}/shims/core.cpp ${ROOT}/shims/vfs.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/thread.cpp ${ROOT}/runtime/src/loader.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(activation_context PRIVATE ${ROOT}/runtime/include)
target_compile_features(activation_context PRIVATE cxx_std_17)
target_compile_options(activation_context PRIVATE -UNDEBUG)
target_link_libraries(activation_context PRIVATE Threads::Threads)
add_test(NAME activation_context COMMAND activation_context)
set_tests_properties(activation_context PROPERTIES TIMEOUT 20)
