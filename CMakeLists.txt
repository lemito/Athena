cmake_minimum_required(VERSION 3.25)
project(Athena LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_GENERATOR MATCHES "Ninja")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS athena_sdk=1 athena_link=1)
    set(CMAKE_JOB_POOL_LINK athena_link)
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/DownloadUserver.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/userver-pins.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/AthenaOpenapi.cmake)

set(ATHENA_USERVER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/userver"
    CACHE PATH "Local userver sources (use the checkout as-is)")
if(NOT EXISTS "${ATHENA_USERVER_SOURCE_DIR}/CMakeLists.txt" AND
   NOT ATHENA_USERVER_SOURCE_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/third_party/userver")
    message(FATAL_ERROR "Cannot find userver at ${ATHENA_USERVER_SOURCE_DIR}")
endif()

enable_testing()

if(NOT USERVER_PYTHON_PATH)
    find_program(ATHENA_PYTHON_312 NAMES python3.12 REQUIRED)
    set(USERVER_PYTHON_PATH "${ATHENA_PYTHON_312}" CACHE FILEPATH "Python interpreter for userver" FORCE)
endif()

set(USERVER_FEATURE_CHAOTIC ON CACHE BOOL "Enable Chaotic code generation")
set(USERVER_FEATURE_CHAOTIC_OPENAPI ON CACHE BOOL "Enable Chaotic OpenAPI")
set(USERVER_FEATURE_GRPC ON CACHE BOOL "Enable gRPC")
set(USERVER_FEATURE_GRPC_REFLECTION ON CACHE BOOL "Enable gRPC reflection")
set(USERVER_FEATURE_YDB ON CACHE BOOL "Enable YDB")
set(USERVER_FEATURE_KAFKA ON CACHE BOOL "Enable Kafka")
set(USERVER_FEATURE_CLICKHOUSE ON CACHE BOOL "Enable optional click analytics")
set(USERVER_FEATURE_TESTSUITE ON CACHE BOOL "Enable testsuite")
set(USERVER_FEATURE_UTEST ON CACHE BOOL "Enable utests")

download_userver(
    SOURCE_DIR "${ATHENA_USERVER_SOURCE_DIR}"
    GIT_TAG "${ATHENA_USERVER_PIN}"
)
athena_setup_openapi_codegen()

option(ATHENA_LOW_MEMORY_BUILD "Reduce GCC memory use when building YDB topic clients" OFF)
if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # The SDK enables debug info even in Release; these template-heavy files can
    # exhaust memory when two compiler processes run on a small development host.
    foreach(sdk_target IN ITEMS client-ydb_topic-impl client-ydb_federated_topic-impl)
        if(TARGET ${sdk_target})
            if(CMAKE_GENERATOR MATCHES "Ninja")
                set_property(TARGET ${sdk_target} PROPERTY JOB_POOL_COMPILE athena_sdk)
            endif()
            target_compile_options(${sdk_target} PRIVATE
                -g0 --param=ggc-min-expand=10 --param=ggc-min-heapsize=32768)
        endif()
    endforeach()
endif()

foreach(required_feature IN ITEMS
    USERVER_FEATURE_CHAOTIC
    USERVER_FEATURE_CHAOTIC_OPENAPI
    USERVER_FEATURE_GRPC
    USERVER_FEATURE_GRPC_REFLECTION
    USERVER_FEATURE_YDB
    USERVER_FEATURE_KAFKA
    USERVER_FEATURE_CLICKHOUSE
    USERVER_FEATURE_TESTSUITE
    USERVER_FEATURE_UTEST
)
    if(NOT ${required_feature})
        message(FATAL_ERROR "Athena requires ${required_feature}=ON")
    endif()
endforeach()

foreach(required_target IN ITEMS userver::core userver::ydb userver::kafka userver::utest)
    if(NOT TARGET ${required_target})
        message(FATAL_ERROR "Athena requires missing target ${required_target}")
    endif()
endforeach()

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_compile_options(-Wno-missing-template-arg-list-after-template-kw)
endif()

# Lib
add_subdirectory(library/cpp)

# Services
add_subdirectory(services/gateway)
add_subdirectory(services/link_short)
add_subdirectory(services/auth)

add_subdirectory(services/bookkeeper)

option(ATHENA_BUILD_AGENTHUB "Build the optional AgentHub service" ON)
if(ATHENA_BUILD_AGENTHUB)
    add_subdirectory(services/agenthub)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_subdirectory(services/agentd)
    endif()
endif()
