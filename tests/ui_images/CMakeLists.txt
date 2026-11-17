cmake_minimum_required(VERSION 3.20)
project(wrc4_ui_image_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(ui_image_capabilities test_images.cpp
  ${ROOT}/shims/user32/images.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(ui_image_capabilities PRIVATE ${ROOT}/runtime/include)
target_compile_features(ui_image_capabilities PRIVATE cxx_std_17)
target_compile_options(ui_image_capabilities PRIVATE -UNDEBUG)
target_link_libraries(ui_image_capabilities PRIVATE Threads::Threads)
add_test(NAME ui_image_capabilities COMMAND ui_image_capabilities)
set_tests_properties(ui_image_capabilities PROPERTIES TIMEOUT 15)
