cmake_minimum_required(VERSION 3.22)
project(snowflakeId_generator CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

add_library(snowflakeId_generator gen.cpp)

add_executable(test_a tests/test.cpp)
target_link_libraries(test_a snowflakeId_generator)