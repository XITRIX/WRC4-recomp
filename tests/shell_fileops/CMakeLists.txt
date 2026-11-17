cmake_minimum_required(VERSION 3.20)
project(wrc4_shell_file_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(shell_private_delete test_fileops.cpp
  ${ROOT}/shims/shell32/fileops.cpp ${ROOT}/shims/kernel32/file.cpp ${ROOT}/shims/vfs.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(shell_private_delete PRIVATE ${ROOT} ${ROOT}/runtime/include)
target_compile_features(shell_private_delete PRIVATE cxx_std_17)
target_compile_options(shell_private_delete PRIVATE -UNDEBUG)
target_link_libraries(shell_private_delete PRIVATE Threads::Threads)
add_test(NAME shell_private_delete COMMAND shell_private_delete)
set_tests_properties(shell_private_delete PROPERTIES TIMEOUT 20)
