userver_setup_environment()

add_library(snowflake_id_generator gen.cpp)
target_include_directories(snowflake_id_generator PUBLIC ${CMAKE_SOURCE_DIR})

add_executable(snowflake_id_generator_unittest tests/test.cpp)
target_link_libraries(
    snowflake_id_generator_unittest
    PRIVATE snowflake_id_generator userver::utest
)
add_google_tests(snowflake_id_generator_unittest)
