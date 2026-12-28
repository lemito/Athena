userver_setup_environment()
athena_prepare_openapi("${CMAKE_CURRENT_BINARY_DIR}/openapi.yaml"
    "${CMAKE_SOURCE_DIR}/schemas/agenthub/openapi.yaml")
userver_target_generate_openapi_handlers(agenthub-chgen-handlers
    NAME agenthub
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/handlers"
    SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src"
    SCHEMAS "${CMAKE_CURRENT_BINARY_DIR}/openapi.yaml")
target_include_directories(agenthub-chgen-handlers PRIVATE src ${CMAKE_SOURCE_DIR})
target_link_libraries(agenthub-chgen-handlers userver::ydb)
add_executable(agenthub src/main.cpp src/hub.cpp src/jobs.cpp)
target_link_libraries(agenthub PRIVATE userver::core userver::ydb athena_auth agenthub-chgen-handlers)
target_include_directories(agenthub PRIVATE ${CMAKE_SOURCE_DIR})
userver_generate_config_yaml(agenthub
    BASE_CONFIGS "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/config.yaml")
if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(TARGET agenthub PROPERTY JOB_POOL_COMPILE athena_sdk)
endif()
install(TARGETS agenthub RUNTIME DESTINATION bin COMPONENT agenthub)
install(DIRECTORY configs/ DESTINATION etc/agenthub COMPONENT agenthub)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/config.yaml"
    DESTINATION etc/agenthub COMPONENT agenthub)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(SQLite3 REQUIRED)
    add_executable(agenthub_jobs_test src/jobs.cpp tests/jobs_test.cpp)
    target_include_directories(agenthub_jobs_test PRIVATE src)
    target_compile_definitions(agenthub_jobs_test PRIVATE
        JOB_MIGRATION="${CMAKE_CURRENT_SOURCE_DIR}/ydb/migrations/0002_jobs.sql")
    target_link_libraries(agenthub_jobs_test PRIVATE GTest::gtest_main)
    if(TARGET SQLite3::SQLite3)
        target_link_libraries(agenthub_jobs_test PRIVATE SQLite3::SQLite3)
    else()
        target_link_libraries(agenthub_jobs_test PRIVATE SQLite::SQLite3)
    endif()
    add_test(NAME agenthub_jobs_test COMMAND agenthub_jobs_test)
endif()
