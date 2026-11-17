cmake_minimum_required(VERSION 3.20)
project(wrc4_resource_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(pe_resources test_resources.cpp ${ROOT}/shims/resources/resources.cpp
  ${ROOT}/shims/core.cpp ${ROOT}/runtime/src/memory.cpp
  ${ROOT}/runtime/src/heap.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(pe_resources PRIVATE ${ROOT}/runtime/include)
target_compile_features(pe_resources PRIVATE cxx_std_20)
target_compile_options(pe_resources PRIVATE -UNDEBUG)
target_link_libraries(pe_resources PRIVATE Threads::Threads)
add_test(NAME mapped_pe_resources COMMAND pe_resources)
set_tests_properties(mapped_pe_resources PROPERTIES TIMEOUT 20)
