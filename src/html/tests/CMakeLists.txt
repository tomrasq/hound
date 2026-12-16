add_executable(test_html test_html.cpp)

target_link_libraries(test_html PRIVATE
    hound_html
)

add_test(NAME test_html COMMAND test_html)