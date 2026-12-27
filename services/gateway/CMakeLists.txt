cmake_minimum_required(VERSION 3.12...3.31)
project(gateway CXX)

userver_setup_environment()

# Common sources
include_directories(src)

add_library(
    ${PROJECT_NAME}_objs OBJECT
    src/greeting.cpp
    src/hello.cpp
    src/hello_grpc.cpp
    src/gateway_components.cpp
    src/auth_checker.cpp
    src/auth_proxy.cpp
    src/notes_proxy.cpp
    src/agenthub_proxy.cpp
    src/readiness.cpp
)
target_link_libraries(
    ${PROJECT_NAME}_objs
    PUBLIC userver::core
           userver::grpc
           athena_auth
)
target_include_directories(${PROJECT_NAME}_objs PUBLIC ${CMAKE_SOURCE_DIR})

userver_add_grpc_library(${PROJECT_NAME}_proto PROTOS handlers/hello.proto)
target_link_libraries(${PROJECT_NAME}_objs PUBLIC ${PROJECT_NAME}_proto)

set(SCHEMAS
    "${CMAKE_SOURCE_DIR}/schemas/link_shortner/openapi.yaml"
)

# Chaotic does not translate http/bearer. Validate the native auth middleware
# configuration before passing a build-only copy of the schema to the generator.
set(GATEWAY_SCHEMA "${CMAKE_CURRENT_BINARY_DIR}/openapi.yaml")
set(GATEWAY_INPUTS
    "${CMAKE_CURRENT_SOURCE_DIR}/prepare_openapi.py"
    "${CMAKE_SOURCE_DIR}/schemas/gateway/openapi.yaml"
    "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${GATEWAY_INPUTS})
get_property(CHAOTIC_PYTHON GLOBAL PROPERTY userver_chaotic_python_binary)
execute_process(
    COMMAND "${CHAOTIC_PYTHON}" ${GATEWAY_INPUTS} "${GATEWAY_SCHEMA}"
    COMMAND_ERROR_IS_FATAL ANY
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/schemas/agenthub/openapi.yaml")
execute_process(
    COMMAND "${CHAOTIC_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/prepare_openapi.py"
        "${CMAKE_SOURCE_DIR}/schemas/agenthub/openapi.yaml"
        "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
        "${CMAKE_CURRENT_BINARY_DIR}/agenthub-server.yaml"
    COMMAND_ERROR_IS_FATAL ANY
)
athena_prepare_openapi("${CMAKE_CURRENT_BINARY_DIR}/agenthub.yaml"
    "${CMAKE_SOURCE_DIR}/schemas/agenthub/openapi.yaml")
athena_prepare_openapi("${CMAKE_CURRENT_BINARY_DIR}/bookkeeper.yaml"
    "${CMAKE_SOURCE_DIR}/schemas/bookkeeper/openapi.yaml")

foreach(API IN ITEMS bookkeeper agenthub)
    userver_target_generate_openapi_client(
        ${PROJECT_NAME}-${API}-client
        NAME ${API}
        OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/${API}-client"
        SCHEMAS "${CMAKE_CURRENT_BINARY_DIR}/${API}.yaml"
    )
    target_link_libraries(${PROJECT_NAME}_objs PUBLIC ${PROJECT_NAME}-${API}-client)
endforeach()

userver_target_generate_openapi_client(
    ${PROJECT_NAME}-chgen-client
    NAME gateway
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/client"
    SCHEMAS ${SCHEMAS}
)
target_link_libraries(${PROJECT_NAME}_objs PUBLIC ${PROJECT_NAME}-chgen-client)


userver_target_generate_openapi_handlers(
    ${PROJECT_NAME}-chgen-handlers
    NAME gateway
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/handlers"
    SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src"
    SCHEMAS ${GATEWAY_SCHEMA}
        "${CMAKE_CURRENT_BINARY_DIR}/agenthub-server.yaml"
)
target_link_libraries(${PROJECT_NAME}-chgen-handlers ${PROJECT_NAME}-chgen-client)
target_link_libraries(${PROJECT_NAME}-chgen-handlers
    ${PROJECT_NAME}-bookkeeper-client ${PROJECT_NAME}-agenthub-client)
target_include_directories(${PROJECT_NAME}-chgen-handlers PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME}_objs PUBLIC ${PROJECT_NAME}-chgen-handlers)

# The Service
add_executable(${PROJECT_NAME} src/main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE ${PROJECT_NAME}_objs)

# /// [generate-config]
userver_generate_config_yaml(
    ${PROJECT_NAME}
    BASE_CONFIGS
        "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/config.yaml"
)
# /// [generate-config]

# Unit Tests
add_executable(${PROJECT_NAME}_unittest src/greeting_test.cpp)
target_link_libraries(${PROJECT_NAME}_unittest PRIVATE ${PROJECT_NAME}_objs userver::utest)
add_google_tests(${PROJECT_NAME}_unittest)

# Benchmarks
add_executable(${PROJECT_NAME}_benchmark src/greeting_benchmark.cpp)
target_link_libraries(${PROJECT_NAME}_benchmark PRIVATE ${PROJECT_NAME}_objs userver::ubench)
add_google_benchmark_tests(${PROJECT_NAME}_benchmark)

# Functional testing
userver_testsuite_add_simple(CONFIG_PATH "${CMAKE_CURRENT_BINARY_DIR}/config.yaml")

# Install
include(GNUInstallDirs)

if(DEFINED ENV{PREFIX})
    message(STATUS "Set install prefix: $ENV{PREFIX}")
    file(TO_CMAKE_PATH "$ENV{PREFIX}" PREFIX_PATH)
    set(CMAKE_INSTALL_PREFIX "${PREFIX_PATH}")
endif()

file(GLOB CONFIGS_FILES ${CMAKE_CURRENT_SOURCE_DIR}/configs/*.yaml ${CMAKE_CURRENT_SOURCE_DIR}/configs/*.json)

install(
    TARGETS ${PROJECT_NAME}
    DESTINATION ${CMAKE_INSTALL_BINDIR}
    COMPONENT ${PROJECT_NAME}
)
install(
    FILES ${CONFIGS_FILES}
    DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/${PROJECT_NAME}
    COMPONENT ${PROJECT_NAME}
)

if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(TARGET gateway_objs gateway gateway-chgen-handlers PROPERTY JOB_POOL_COMPILE athena_sdk)
endif()
