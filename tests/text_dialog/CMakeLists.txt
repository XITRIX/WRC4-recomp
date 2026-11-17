cmake_minimum_required(VERSION 3.20)
project(wrc4_text_dialog_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(text_dialog_service test_service.cpp ${ROOT}/shims/input/text_input.cpp)
target_compile_features(text_dialog_service PRIVATE cxx_std_17)
target_compile_options(text_dialog_service PRIVATE -UNDEBUG)
target_link_libraries(text_dialog_service PRIVATE Threads::Threads)
add_test(NAME original_text_dialog_service COMMAND text_dialog_service)
set_tests_properties(original_text_dialog_service PROPERTIES TIMEOUT 15)
add_executable(text_dialog_bindings test_bindings.cpp
  ${ROOT}/shims/game/text_dialog.cpp ${ROOT}/shims/input/text_input.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(text_dialog_bindings PRIVATE ${ROOT}/runtime/include)
target_compile_definitions(text_dialog_bindings PRIVATE WRC4_TEST_TEXT_DIALOG=1)
target_compile_features(text_dialog_bindings PRIVATE cxx_std_17)
target_compile_options(text_dialog_bindings PRIVATE -UNDEBUG)
target_link_libraries(text_dialog_bindings PRIVATE Threads::Threads)
add_test(NAME original_text_dialog_binding_abi COMMAND text_dialog_bindings)
add_executable(profile_name_limit test_name_limits.cpp ${ROOT}/shims/game/name_limits.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(profile_name_limit PRIVATE ${ROOT}/runtime/include)
target_compile_features(profile_name_limit PRIVATE cxx_std_17)
target_compile_options(profile_name_limit PRIVATE -UNDEBUG)
target_link_libraries(profile_name_limit PRIVATE Threads::Threads)
add_test(NAME original_profile_name_capacity_abi COMMAND profile_name_limit)
