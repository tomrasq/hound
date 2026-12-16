cmake_minimum_required(VERSION 3.16)

# DOM library (header-only for now, but could have implementation later)
add_library(hound_dom INTERFACE)
target_include_directories(hound_dom INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})