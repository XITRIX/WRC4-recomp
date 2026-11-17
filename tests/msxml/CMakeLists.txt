cmake_minimum_required(VERSION 3.20)
project(wrc4_msxml_tests LANGUAGES CXX)
enable_testing()
find_package(Threads REQUIRED)
get_filename_component(ROOT ../.. ABSOLUTE)
add_executable(msxml_dom test_msxml.cpp
  ${ROOT}/shims/msxml/msxml.cpp ${ROOT}/shims/oleaut32/automation.cpp ${ROOT}/shims/core.cpp
  ${ROOT}/third_party/pugixml/src/pugixml.cpp
  ${ROOT}/runtime/src/memory.cpp ${ROOT}/runtime/src/heap.cpp
  ${ROOT}/runtime/src/dispatch.cpp ${ROOT}/runtime/src/loader.cpp)
target_include_directories(msxml_dom PRIVATE ${ROOT} ${ROOT}/runtime/include)
target_compile_features(msxml_dom PRIVATE cxx_std_17)
target_compile_options(msxml_dom PRIVATE -UNDEBUG)
target_compile_definitions(msxml_dom PRIVATE XML_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/launcher_schema_fixture.xml")
target_link_libraries(msxml_dom PRIVATE Threads::Threads)
add_test(NAME guest_msxml_dom COMMAND msxml_dom)
set_tests_properties(guest_msxml_dom PROPERTIES TIMEOUT 20)
