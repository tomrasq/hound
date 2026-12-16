cmake_minimum_required(VERSION 3.20)

project(hound
  VERSION 0.1.0
  DESCRIPTION "Lightweight modular web browser"
  LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(HOUND_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)
option(HOUND_FETCH_SDL2 "Fetch SDL2 if not found on system" ON)

# Enable CTest *before* descending into src/: css_engine/tests calls add_test,
# which is only registered once CTest is enabled. (Previously include(CTest)
# ran after add_subdirectory(src), so `ctest` found no tests.)
include(CTest)

add_subdirectory(src)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
