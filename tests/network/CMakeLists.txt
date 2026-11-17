cmake_minimum_required(VERSION 3.20)
project(wrc4_offline_network_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(offline_network test_offline.cpp
  ${ROOT}/shims/ws2_32/ws2_32.cpp ${ROOT}/shims/ws2_32/iphlpapi.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp ${ROOT}/runtime/src/thread.cpp
  ${ROOT}/runtime/src/loader.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(offline_network PRIVATE ${ROOT}/runtime/include)
target_compile_features(offline_network PRIVATE cxx_std_17)
target_compile_options(offline_network PRIVATE -UNDEBUG)
target_link_libraries(offline_network PRIVATE Threads::Threads)
add_test(NAME offline_network COMMAND offline_network)
set_tests_properties(offline_network PROPERTIES TIMEOUT 20)
