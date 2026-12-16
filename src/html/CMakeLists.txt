cmake_minimum_required(VERSION 3.16)

# HTML parser library: bytes/string -> DOM tree. No rendering, no network,
# no CSS (see docs/PROTOCOL.md §1). Header-only DOM dependency (hound_dom).
add_library(hound_html STATIC
    parser.cpp
)

target_include_directories(hound_html PUBLIC
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(hound_html PUBLIC
    hound_dom
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(hound_html PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()