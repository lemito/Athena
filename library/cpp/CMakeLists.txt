# All libs
userver_setup_environment()

add_subdirectory(snowflake_id_generator)

add_library(athena_auth auth/bearer_token.cpp)
target_include_directories(athena_auth PUBLIC ${CMAKE_SOURCE_DIR})

add_executable(auth_unittest auth/bearer_token_test.cpp)
target_link_libraries(auth_unittest PRIVATE athena_auth userver::utest)
target_include_directories(auth_unittest PRIVATE ${CMAKE_SOURCE_DIR})
add_google_tests(auth_unittest)