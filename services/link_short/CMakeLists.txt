cmake_minimum_required(VERSION 3.12...3.31)
project(link_short CXX)

userver_setup_environment()

include_directories(src)

add_library(
    ${PROJECT_NAME}_objs OBJECT

    src/link_service_component.cpp
    src/click_consumer.cpp
    src/analytics.cpp

    src/components/link_repository/LinkRepository.cpp
)

set(SCHEMAS
    "${CMAKE_SOURCE_DIR}/schemas/link_shortner/openapi.yaml"
)
userver_target_generate_openapi_handlers(
    ${PROJECT_NAME}-chgen-handlers
    NAME link_short
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/handlers"
    SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/handlers"
    SCHEMAS ${SCHEMAS}
)
target_link_libraries(${PROJECT_NAME}-chgen-handlers userver::ydb userver::kafka userver::clickhouse)
target_include_directories(${PROJECT_NAME}-chgen-handlers PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME}_objs PUBLIC ${PROJECT_NAME}-chgen-handlers snowflake_id_generator)

target_link_libraries(
    ${PROJECT_NAME}_objs
    PUBLIC userver::core userver::ydb userver::clickhouse athena_events athena_auth
)


# The Service
add_executable(${PROJECT_NAME} src/main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE ${PROJECT_NAME}_objs)

userver_generate_config_yaml(
    ${PROJECT_NAME}
    BASE_CONFIGS
        "${CMAKE_CURRENT_BINARY_DIR}/src/handlers/config.chaotic.yaml"
        "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/config.yaml"
)

# Unit Tests
# add_executable(${PROJECT_NAME}_unittest src/greeting_test.cpp)
# target_link_libraries(${PROJECT_NAME}_unittest PRIVATE ${PROJECT_NAME}_objs userver::utest)
# add_google_tests(${PROJECT_NAME}_unittest)

# Benchmarks
# add_executable(${PROJECT_NAME}_benchmark src/greeting_benchmark.cpp)
# target_link_libraries(${PROJECT_NAME}_benchmark PRIVATE ${PROJECT_NAME}_objs userver::ubench)
# add_google_benchmark_tests(${PROJECT_NAME}_benchmark)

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
