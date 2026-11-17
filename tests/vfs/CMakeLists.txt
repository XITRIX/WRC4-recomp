cmake_minimum_required(VERSION 3.20)
project(wrc4_vfs_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(file_cow test_file_cow.cpp
  ${ROOT}/shims/vfs.cpp ${ROOT}/shims/kernel32/file.cpp
  ${ROOT}/shims/kernel32/profile.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(file_cow PRIVATE ${ROOT} ${ROOT}/runtime/include)
target_compile_features(file_cow PRIVATE cxx_std_20)
target_compile_options(file_cow PRIVATE -UNDEBUG)
target_link_libraries(file_cow PRIVATE Threads::Threads)
add_test(NAME install_copy_on_write COMMAND file_cow)
set_tests_properties(install_copy_on_write PROPERTIES TIMEOUT 30)
add_executable(save_mapping test_save_mapping.cpp ${ROOT}/shims/vfs.cpp)
target_include_directories(save_mapping PRIVATE ${ROOT} ${ROOT}/runtime/include)
target_compile_features(save_mapping PRIVATE cxx_std_20)
target_compile_options(save_mapping PRIVATE -UNDEBUG)
target_link_libraries(save_mapping PRIVATE Threads::Threads)
add_test(NAME save_mapping COMMAND save_mapping)
add_executable(device_paths test_device_paths.cpp ${ROOT}/shims/vfs.cpp ${ROOT}/shims/kernel32/profile.cpp
  ${ROOT}/shims/core.cpp ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(device_paths PRIVATE ${ROOT} ${ROOT}/runtime/include)
target_compile_definitions(device_paths PRIVATE WRC4_TEST_DEVOPTAB=1)
target_compile_features(device_paths PRIVATE cxx_std_20)
target_compile_options(device_paths PRIVATE -UNDEBUG)
target_link_libraries(device_paths PRIVATE Threads::Threads)
add_test(NAME device_mount_paths COMMAND device_paths)
