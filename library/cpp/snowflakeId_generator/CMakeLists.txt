set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

add_library(snowflakeId_generator gen.cpp)
target_include_directories(snowflakeId_generator PUBLIC ${CMAKE_SOURCE_DIR})

add_executable(test_a tests/test.cpp)
target_link_libraries(test_a snowflakeId_generator)