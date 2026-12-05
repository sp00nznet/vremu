cmake_minimum_required(VERSION 3.20)
project(vremu CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # for clangd

if(NOT WIN32)
  message(FATAL_ERROR "vremu is Windows only.")
endif()
# The SteamVR driver folder is driver/vremu; the library goes in its bin/win64 dir.
set(VREMU_BIN ${CMAKE_SOURCE_DIR}/driver/vremu/bin/win64)

# Valve's hand-skeleton sample (BSD-3, unchanged) gives the wands finger bones; see NOTICE.
add_library(driver_vremu SHARED src/driver.cpp third_party/openvr-samples/hand_simulation.cpp)
target_include_directories(driver_vremu SYSTEM PRIVATE third_party/openvr third_party/openvr-samples)
target_link_libraries(driver_vremu PRIVATE d3d11 dxgi)
set_target_properties(driver_vremu PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden
  RUNTIME_OUTPUT_DIRECTORY ${VREMU_BIN} LIBRARY_OUTPUT_DIRECTORY ${VREMU_BIN})
foreach(cfg Debug Release RelWithDebInfo)
  string(TOUPPER ${cfg} CFG)
  set_target_properties(driver_vremu PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${CFG} ${VREMU_BIN} LIBRARY_OUTPUT_DIRECTORY_${CFG} ${VREMU_BIN})
endforeach()
if(MSVC)
  set_source_files_properties(src/driver.cpp PROPERTIES COMPILE_OPTIONS /W4)
  set_source_files_properties(third_party/openvr-samples/hand_simulation.cpp PROPERTIES COMPILE_OPTIONS /W0)  # upstream code
  set_property(TARGET driver_vremu PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")  # no VC++ redist needed
endif()

enable_testing()
add_executable(math_test tests/math_test.cpp)
add_test(NAME math COMMAND math_test)
