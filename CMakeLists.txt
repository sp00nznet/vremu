cmake_minimum_required(VERSION 3.20)
project(vremu CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # for clangd

# The SteamVR driver folder is driver/vremu; the library goes in its bin/<platform> dir.
if(WIN32)
  set(VREMU_BIN ${CMAKE_SOURCE_DIR}/driver/vremu/bin/win64)
else()
  set(VREMU_BIN ${CMAKE_SOURCE_DIR}/driver/vremu/bin/linux64)
endif()

add_library(driver_vremu SHARED src/driver.cpp)
target_include_directories(driver_vremu SYSTEM PRIVATE third_party/openvr)
set_target_properties(driver_vremu PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden
  RUNTIME_OUTPUT_DIRECTORY ${VREMU_BIN} LIBRARY_OUTPUT_DIRECTORY ${VREMU_BIN})
foreach(cfg Debug Release RelWithDebInfo)
  string(TOUPPER ${cfg} CFG)
  set_target_properties(driver_vremu PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${CFG} ${VREMU_BIN} LIBRARY_OUTPUT_DIRECTORY_${CFG} ${VREMU_BIN})
endforeach()
if(MSVC)
  target_compile_options(driver_vremu PRIVATE /W4)
  set_property(TARGET driver_vremu PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")  # no VC++ redist needed
endif()

enable_testing()
add_executable(math_test tests/math_test.cpp)
add_test(NAME math COMMAND math_test)
