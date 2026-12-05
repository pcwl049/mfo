cmake_minimum_required(VERSION 3.26)
project(MFO VERSION 0.1.6 LANGUAGES C CXX)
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

set(MFO_UPDATE_FEED_URL "https://101-37-64-57.sslip.io/latest.json" CACHE STRING "HTTPS URL of the MFO stable update announcement")
if(NOT MFO_UPDATE_FEED_URL STREQUAL "" AND
   NOT MFO_UPDATE_FEED_URL MATCHES "^https://[A-Za-z0-9.-]+/[A-Za-z0-9/_.-]+$")
  message(FATAL_ERROR "MFO_UPDATE_FEED_URL must be a fixed HTTPS URL without credentials, port or query")
endif()

add_library(host_core src/protocol.cpp src/runtime.cpp src/network.cpp
  src/backend.cpp src/catalog_watcher.cpp src/host_options.cpp src/module_store.cpp src/update_client.cpp
  src/receiver_service.cpp src/receiver_mdns.cpp)
target_include_directories(host_core PUBLIC src)
target_compile_options(host_core PRIVATE /utf-8 /W4 /permissive-)
target_compile_definitions(host_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN MFO_UPDATE_FEED_URL=L"${MFO_UPDATE_FEED_URL}")
target_link_libraries(host_core PRIVATE nlohmann_json::nlohmann_json ws2_32 winhttp iphlpapi shell32 dnsapi bcrypt ole32 advapi32)

option(HOST_BUILD_UI "Build the Mokufu desktop shell" ON)
add_executable(mfo-modules src/module_manager.cpp)
target_compile_options(mfo-modules PRIVATE /utf-8 /W4)
target_link_libraries(mfo-modules PRIVATE host_core)
add_executable(mfo-backend src/backend_main.cpp)
target_compile_options(mfo-backend PRIVATE /utf-8 /W4)
target_link_libraries(mfo-backend PRIVATE host_core)

# External manifests belong to the installation or the directory given by --modules.
add_custom_target(host_module_dir ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:mfo-backend>/modules")
add_dependencies(mfo-backend host_module_dir)
if(HOST_BUILD_UI)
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
  include(cmake/MfoNativeRuntime.cmake)
  add_executable(mfo WIN32 src/update_ui.cpp src/main.cpp src/backdrop.cpp src/window_state.cpp src/ui.cpp)
  FetchContent_GetProperties(imgui SOURCE_DIR mfo_imgui_dir)
  target_sources(mfo PRIVATE src/native_shell.cpp "${mfo_imgui_dir}/backends/imgui_impl_win32.cpp" "${mfo_imgui_dir}/backends/imgui_impl_dx11.cpp")
  target_include_directories(mfo PRIVATE "${mfo_imgui_dir}/backends")
  target_link_libraries(mfo PRIVATE d3d11 dxgi windowsapp CoreMessaging)
  enable_language(RC)
  target_sources(mfo PRIVATE resources/app.rc)
  set_property(SOURCE resources/app.rc PROPERTY OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/resources/mfo.ico")
  target_compile_options(mfo PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/permissive->)
  target_compile_definitions(mfo PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN MFO_VERSION="${PROJECT_VERSION}")
  target_link_libraries(mfo PRIVATE host_core mokufu nlohmann_json::nlohmann_json shell32 comctl32 comdlg32 user32 gdi32 dwmapi advapi32)
  add_custom_target(host_ui_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${MOKUFU_SOURCE_DIR}/themes" "$<TARGET_FILE_DIR:mfo>/themes"
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${PROJECT_SOURCE_DIR}/themes" "$<TARGET_FILE_DIR:mfo>/themes"
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${MOKUFU_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:mfo>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${MOKUFU_SOURCE_DIR}/third_party/licenses" "$<TARGET_FILE_DIR:mfo>/licenses"
    VERBATIM)
  add_dependencies(mfo host_module_dir host_ui_assets)
endif()
enable_testing()
foreach(suite protocol runtime network incoming receiver_service backend catalog_watcher avatar_state update_client)
  add_executable(${suite}_test tests/${suite}_test.cpp)
  target_compile_options(${suite}_test PRIVATE /utf-8 /W4)
  target_link_libraries(${suite}_test PRIVATE host_core nlohmann_json::nlohmann_json)
  add_test(NAME ${suite} COMMAND ${suite}_test)
endforeach()

add_executable(host_flow_test tests/host_flow_test.cpp)
target_link_libraries(host_flow_test PRIVATE host_core ws2_32)
add_test(NAME host_flow COMMAND host_flow_test)
add_test(NAME backend_smoke COMMAND mfo-backend --smoke)
if(HOST_BUILD_UI)
  add_test(NAME desktop_smoke COMMAND mfo --smoke)
  add_executable(update_ui_test tests/update_ui_test.cpp src/update_ui.cpp)
  target_include_directories(update_ui_test PRIVATE src)
  target_compile_options(update_ui_test PRIVATE /utf-8 /W4)
  target_compile_definitions(update_ui_test PRIVATE MFO_VERSION="${PROJECT_VERSION}" NOMINMAX WIN32_LEAN_AND_MEAN)
  add_test(NAME update_ui COMMAND update_ui_test)
endif()

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME module_manager COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/tests/module_manager_test.py"
           "$<TARGET_FILE:mfo-modules>")
  add_test(NAME live_management COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/tests/live_management_test.py"
           "$<TARGET_FILE:mfo-backend>" "$<TARGET_FILE:mfo-modules>")
  set_tests_properties(module_manager live_management PROPERTIES TIMEOUT 75)
endif()
