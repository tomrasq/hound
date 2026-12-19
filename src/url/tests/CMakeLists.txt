add_executable(test_url test_url.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../url.cpp
)

target_include_directories(test_url PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_SOURCE_DIR}/src
)

add_test(NAME test_url COMMAND test_url)
