# Cross-module integration / robustness tests.
#
# Module-local unit tests live beside their module (e.g. src/css_engine/tests).
# This directory holds tests that span more than one module.

# Layout pipeline fuzz: drives layout::build (parse -> resolve -> bridge ->
# style pass) and layout_boxes (geometry) with hostile CSS over a rich DOM.
# The layout and CSS-DTO sources are not yet standalone libraries (see
# HORIZON.md A.2 / PROTOCOL.md migration), so they are compiled directly here
# and the test links the css_engine + dom libraries.
add_executable(test_layout_fuzz
    test_layout_fuzz.cpp
    ${CMAKE_SOURCE_DIR}/src/layout/document_layout.cpp
    ${CMAKE_SOURCE_DIR}/src/css/simple_css.cpp
    ${CMAKE_SOURCE_DIR}/src/gfx/image.cpp
)

target_include_directories(test_layout_fuzz PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(test_layout_fuzz
    hound_css_parser
    hound_css_resolver
    hound_dom
    png16 z
)

add_test(NAME test_layout_fuzz COMMAND test_layout_fuzz)
set_tests_properties(test_layout_fuzz PROPERTIES TIMEOUT 180)

# Layout box-model unit tests (deterministic geometry assertions). Same
# direct-compilation setup as the fuzz harness, plus hound_html to build the
# DOM from an HTML fragment.
add_executable(test_layout
    test_layout.cpp
    ${CMAKE_SOURCE_DIR}/src/layout/document_layout.cpp
    ${CMAKE_SOURCE_DIR}/src/css/simple_css.cpp
    ${CMAKE_SOURCE_DIR}/src/gfx/image.cpp
)

target_include_directories(test_layout PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(test_layout
    hound_html
    hound_css_parser
    hound_css_resolver
    hound_dom
    png16 z
)

add_test(NAME test_layout COMMAND test_layout)