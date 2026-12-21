cmake_minimum_required(VERSION 3.15)
project(BL2-FXAA-DOF-Fix LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The shader cache test needs nothing from Windows and builds anywhere.
add_executable(shader_cache_test tests/shader_cache_test.cpp src/fxaa_patch.cpp)

if(NOT WIN32)
  message(STATUS "Not targeting Windows: building only shader_cache_test")
  return()
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "Borderlands 2 is a 32-bit game: configure a 32-bit (Win32 / i686) build")
endif()

enable_language(RC)

add_library(BL2-FXAA-DOF-Fix SHARED
  src/dllmain.cpp
  src/fxaa_patch.cpp
  src/hooks.cpp
  src/log.cpp
  src/version.rc)
set_target_properties(BL2-FXAA-DOF-Fix PROPERTIES PREFIX "" SUFFIX ".asi")
target_compile_definitions(BL2-FXAA-DOF-Fix PRIVATE NOMINMAX)

# Compile-time check of the D3D9 vtable slots.
add_executable(vtable_slots tests/vtable_slots.cpp)

if(MSVC)
  # Static runtime, so the ASI needs no Visual C++ redistributable.
  set_property(TARGET BL2-FXAA-DOF-Fix PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_definitions(BL2-FXAA-DOF-Fix PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(BL2-FXAA-DOF-Fix PRIVATE /W4 /EHs-c- /GR-)
else()
  target_compile_options(BL2-FXAA-DOF-Fix PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections)
  # --no-insert-timestamp: identical source gives an identical file, so builds can be compared.
  target_link_options(BL2-FXAA-DOF-Fix PRIVATE -static -static-libgcc -static-libstdc++ -s -Wl,--gc-sections
                      -Wl,--no-insert-timestamp)
endif()
