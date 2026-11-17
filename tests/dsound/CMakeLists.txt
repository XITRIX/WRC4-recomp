cmake_minimum_required(VERSION 3.20)
project(wrc4_dsound_tests LANGUAGES C CXX)
enable_testing()
find_package(Threads REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(dsound_audio test_dsound.cpp
  ${ROOT}/shims/audio/x3daudio.cpp ${ROOT}/third_party/faudio/F3DAudio.c ${ROOT}/shims/kernel32/sync.cpp
  ${ROOT}/shims/core.cpp ${ROOT}/runtime/src/memory.cpp
  ${ROOT}/runtime/src/heap.cpp ${ROOT}/runtime/src/dispatch.cpp)
target_include_directories(dsound_audio PRIVATE ${ROOT}/runtime/include)
target_compile_features(dsound_audio PRIVATE cxx_std_20)
target_compile_options(dsound_audio PRIVATE -UNDEBUG)
target_link_libraries(dsound_audio PRIVATE Threads::Threads SDL3::SDL3)
add_test(NAME directsound_pcm_and_spatial COMMAND dsound_audio)
set_tests_properties(directsound_pcm_and_spatial PROPERTIES TIMEOUT 30)
