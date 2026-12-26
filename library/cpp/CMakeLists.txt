# All libs
userver_setup_environment()

if(NOT TARGET jwt-cpp::jwt-cpp)
    include("${CMAKE_SOURCE_DIR}/cmake/get_cpm.cmake")
    cpmaddpackage(
        NAME jwt-cpp
        VERSION 0.7.0
        URL https://github.com/Thalhammer/jwt-cpp/archive/v0.7.0.tar.gz
        URL_HASH SHA256=b9eb270e3ba8221e4b2bc38723c9a1cb4fa6c241a42908b9a334daff31137406
        OPTIONS "JWT_BUILD_EXAMPLES OFF" "JWT_BUILD_TESTS OFF" "CMAKE_SKIP_INSTALL_RULES ON"
    )
endif()

add_subdirectory(snowflake_id_generator)
add_subdirectory(events)

add_library(athena_auth auth/bearer_token.cpp auth/token_verifier.cpp)
target_include_directories(athena_auth PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(athena_auth PUBLIC jwt-cpp::jwt-cpp)

add_executable(auth_unittest auth/bearer_token_test.cpp auth/token_verifier_test.cpp)
target_link_libraries(auth_unittest PRIVATE athena_auth userver::utest)
target_include_directories(auth_unittest PRIVATE ${CMAKE_SOURCE_DIR})
add_google_tests(auth_unittest)