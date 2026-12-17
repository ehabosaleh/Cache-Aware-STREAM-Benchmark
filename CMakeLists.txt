cmake_minimum_required(VERSION 3.10)
project(STREAM LANGUAGES C)


if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin)
find_package(OpenMP REQUIRED)

add_executable(stream  src/stream.c src/mysecond.c src/llc_detect.c)
target_link_libraries(stream m OpenMP::OpenMP_C)

# Off by default: the resulting binary may not run on other CPUs.
option(STREAM_NATIVE "Optimize for the build machine's CPU" OFF)
if(STREAM_NATIVE)
  include(CheckCCompilerFlag)
  check_c_compiler_flag(-march=native HAVE_MARCH_NATIVE)
  if(NOT HAVE_MARCH_NATIVE)
    message(FATAL_ERROR "STREAM_NATIVE=ON, but the compiler does not support -march=native")
  endif()
  target_compile_options(stream PRIVATE -march=native)
endif()
