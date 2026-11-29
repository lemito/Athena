# All libs
userver_setup_environment()

add_subdirectory(snowflake_id_generator)
add_subdirectory(events)

add_library(athena_auth auth/bearer_token.cpp auth/token_verifier.cpp)
target_include_directories(athena_auth PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(athena_auth PUBLIC jwt-cpp::jwt-cpp)

add_executable(auth_unittest auth/bearer_token_test.cpp auth/token_verifier_test.cpp)
target_link_libraries(auth_unittest PRIVATE athena_auth userver::utest)
target_include_directories(auth_unittest PRIVATE ${CMAKE_SOURCE_DIR})
add_google_tests(auth_unittest)