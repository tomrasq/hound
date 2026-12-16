cmake_minimum_required(VERSION 3.16)

add_executable(test_css_engine test_parser.cpp)

target_include_directories(test_css_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_SOURCE_DIR}/src/dom
)

target_link_libraries(test_css_engine
    hound_css_parser
    hound_css_resolver
    hound_dom
)

add_test(NAME test_css_engine COMMAND test_css_engine)