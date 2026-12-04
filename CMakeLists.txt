cmake_minimum_required(VERSION 3.26)
project(VRChatOscHost VERSION 0.2.0 LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "This host requires Windows and MSVC.")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_CXX_EXTENSIONS OFF)
include(FetchContent)
find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
  FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
  FetchContent_MakeAvailable(json)
endif()

set(MOKUFU_SOURCE_DIR "" CACHE PATH "Path to an existing Mokufu checkout")
if(NOT MOKUFU_SOURCE_DIR)
  message(FATAL_ERROR "Set MOKUFU_SOURCE_DIR to the Mokufu checkout (see README).")
endif()
set(MOKUFU_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(MOKUFU_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
# Mokufu's standalone copy target assumes it is the top-level project.
# EXCLUDE_FROM_ALL builds its library only. Stage assets for our executable below.
block()
  set(BUILD_TESTING OFF)
  add_subdirectory("${MOKUFU_SOURCE_DIR}" mokufu-build EXCLUDE_FROM_ALL)
endblock()

add_library(host_core src/protocol.cpp src/runtime.cpp src/network.cpp src/moekoe_process.cpp)
target_include_directories(host_core PUBLIC src)
target_compile_options(host_core PRIVATE /utf-8 /W4 /permissive-)
target_compile_definitions(host_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(host_core PRIVATE nlohmann_json::nlohmann_json ws2_32 winhttp iphlpapi bcrypt)

add_executable(vrchat-osc-host WIN32 src/main.cpp)
target_compile_options(vrchat-osc-host PRIVATE /utf-8 /permissive-)
target_compile_definitions(vrchat-osc-host PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(vrchat-osc-host PRIVATE host_core mokufu shell32)
# Refresh editable sample manifests even when only a JSON file changed.
add_custom_target(host_resources ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${PROJECT_SOURCE_DIR}/plugins" "$<TARGET_FILE_DIR:vrchat-osc-host>/plugins"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${PROJECT_SOURCE_DIR}/modules" "$<TARGET_FILE_DIR:vrchat-osc-host>/modules"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${MOKUFU_SOURCE_DIR}/themes" "$<TARGET_FILE_DIR:vrchat-osc-host>/themes"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${MOKUFU_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:vrchat-osc-host>/assets"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${MOKUFU_SOURCE_DIR}/third_party/licenses" "$<TARGET_FILE_DIR:vrchat-osc-host>/licenses"
  VERBATIM)
add_dependencies(vrchat-osc-host host_resources)
enable_testing()
foreach(suite protocol runtime network incoming moekoe_process)
  add_executable(${suite}_test tests/${suite}_test.cpp)
  target_compile_options(${suite}_test PRIVATE /utf-8 /W4)
  target_link_libraries(${suite}_test PRIVATE host_core nlohmann_json::nlohmann_json)
  add_test(NAME ${suite} COMMAND ${suite}_test)
endforeach()

add_executable(host_flow_test tests/host_flow_test.cpp)
target_link_libraries(host_flow_test PRIVATE host_core ws2_32)
add_test(NAME host_flow COMMAND host_flow_test "${PROJECT_SOURCE_DIR}/modules")
add_test(NAME desktop_smoke COMMAND vrchat-osc-host --smoke)
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME moekoe_bridge COMMAND "${Python3_EXECUTABLE}" -B -X utf8 "${PROJECT_SOURCE_DIR}/tests/test_moekoe_bridge.py")
  if(DEFINED ENV{MOEKOE_SOURCE})
    add_test(NAME moekoe_host_e2e COMMAND "${Python3_EXECUTABLE}" -B -X utf8
      "${PROJECT_SOURCE_DIR}/tests/moekoe_host_e2e.py" "$<TARGET_FILE:vrchat-osc-host>" "${PROJECT_SOURCE_DIR}/modules")
    set_tests_properties(moekoe_host_e2e moekoe_bridge PROPERTIES ENVIRONMENT "MOEKOE_SOURCE=$ENV{MOEKOE_SOURCE}" TIMEOUT 60)
  endif()
endif()
