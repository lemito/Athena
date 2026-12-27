cmake_minimum_required(VERSION 3.12...3.31)
project(auth CXX)

userver_setup_environment()
include_directories(src)

add_library(
    ${PROJECT_NAME}_objs OBJECT
    src/auth_service_component.cpp
    src/workspace.cpp
)
target_link_libraries(${PROJECT_NAME}_objs PUBLIC userver::core userver::ydb athena_auth athena_events)

set(SCHEMAS
    "${CMAKE_SOURCE_DIR}/schemas/auth/openapi.yaml"
    "${CMAKE_CURRENT_BINARY_DIR}/workspace.yaml"
)
athena_prepare_openapi("${CMAKE_CURRENT_BINARY_DIR}/workspace.yaml"
    "${CMAKE_SOURCE_DIR}/schemas/workspace/openapi.yaml")

userver_target_generate_openapi_handlers(
    ${PROJECT_NAME}-chgen-handlers
    NAME auth
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/handlers"
    SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/handlers"
    SCHEMAS ${SCHEMAS}
)
target_link_libraries(${PROJECT_NAME}-chgen-handlers athena_auth userver::ydb)
target_include_directories(${PROJECT_NAME}-chgen-handlers PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME}_objs PUBLIC ${PROJECT_NAME}-chgen-handlers)

add_executable(${PROJECT_NAME} src/main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE ${PROJECT_NAME}_objs)

userver_generate_config_yaml(
    ${PROJECT_NAME}
    BASE_CONFIGS
        "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/config.yaml"
)

userver_testsuite_add_simple(CONFIG_PATH "${CMAKE_CURRENT_BINARY_DIR}/config.yaml")
