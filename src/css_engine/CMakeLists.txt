cmake_minimum_required(VERSION 3.16)
project(hound_css_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Parser library
add_library(hound_css_parser STATIC
    parser/tokenizer.cpp
    parser/parser.cpp
)

target_include_directories(hound_css_parser PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/types
    ${CMAKE_CURRENT_SOURCE_DIR}/parser
)

target_compile_options(hound_css_parser PRIVATE
    -Wall -Wextra -Wpedantic
)

# Resolver library
add_library(hound_css_resolver STATIC
    resolver/resolver.cpp
    media_query.cpp
)

target_include_directories(hound_css_resolver PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/types
    ${CMAKE_CURRENT_SOURCE_DIR}/resolver
)

target_link_libraries(hound_css_resolver PUBLIC hound_css_parser)

# Combined css_engine library
add_library(hound_css_engine INTERFACE)
target_link_libraries(hound_css_engine INTERFACE hound_css_parser hound_css_resolver)

# Tests
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()