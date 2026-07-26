cmake_minimum_required(VERSION 3.16)

project(protocol_host_tests C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

enable_testing()

add_executable(
    protocol_tests

    test_protocol.c
    ../components/protocol/protocol.c
)

target_include_directories(
    protocol_tests
    PRIVATE
    ../components/protocol/include
)

if(MSVC)
    target_compile_options(
        protocol_tests
        PRIVATE
        /W4
    )
else()
    target_compile_options(
        protocol_tests
        PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
endif()

add_test(
    NAME protocol_tests
    COMMAND protocol_tests
)