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

# Fuzz/robustness harness: mutated + random CSS must never crash, throw, or
# hang the parser/resolver. Deterministic default seed; TIMEOUT is the hang
# backstop (see test_css_fuzz.cpp header for --seed/--iterations/HOUND_FUZZ_TRACE).
add_executable(test_css_fuzz test_css_fuzz.cpp)

target_include_directories(test_css_fuzz PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_SOURCE_DIR}/src/dom
)

target_link_libraries(test_css_fuzz
    hound_css_parser
    hound_css_resolver
    hound_dom
)

add_test(NAME test_css_fuzz COMMAND test_css_fuzz)
set_tests_properties(test_css_fuzz PROPERTIES TIMEOUT 120)