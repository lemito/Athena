cmake_minimum_required(VERSION 3.12...3.31)
project(link_short CXX)

# list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
# include(DownloadUserver)

# find_package(
#     userver
#     COMPONENTS core grpc grpc-reflection ydb
#     QUIET
# )
# if(NOT userver_FOUND)
#     download_userver(TRY_DIR third_party/userver OPTIONS "USERVER_FEATURE_POSTGRESQL OFF" "USERVER_FEATURE_EASY OFF" "USERVER_FEATURE_GRPC ON" "USERVER_FEATURE_YDB ON" "USERVER_FEATURE_GRPC_REFLECTION ON" "USERVER_BUILD_TESTS ON" "USERVER_FEATURE_UTEST ON")
# endif()

userver_setup_environment()

include_directories(src)

add_library(
    ${PROJECT_NAME}_objs OBJECT
    src/greeting.cpp
    src/hello.cpp

    src/components/link_shortener/LinkShortenerService.cpp
    src/components/link_shortener/create_link_handler.cpp
    src/components/link_shortener/follow_link_handler.cpp
    src/components/link_shortener/delete_link_handler.cpp
    src/components/link_shortener/LinkShortenerComponent.cpp
    src/components/link_repository/LinkRepository.cpp
)
#userver_add_grpc_library(${PROJECT_NAME}-proto PROTOS ${CMAKE_SOURCE_DIR}/proto/link_shortner.proto)
userver_add_grpc_library(link_shortner_proto
    SOURCE_PATH "${CMAKE_SOURCE_DIR}/proto"
    PROTOS link_shortner.proto
)

target_link_libraries(
    ${PROJECT_NAME}_objs
    PUBLIC userver::core userver::grpc userver::grpc-reflection userver::ydb
    PRIVATE snowflakeId_generator
)

target_link_libraries(${PROJECT_NAME}_objs PUBLIC link_shortner_proto)


# The Service
add_executable(${PROJECT_NAME} src/main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE ${PROJECT_NAME}_objs)

# Unit Tests
add_executable(${PROJECT_NAME}_unittest src/greeting_test.cpp)
target_link_libraries(${PROJECT_NAME}_unittest PRIVATE ${PROJECT_NAME}_objs userver::utest)
add_google_tests(${PROJECT_NAME}_unittest)

# Benchmarks
add_executable(${PROJECT_NAME}_benchmark src/greeting_benchmark.cpp)
target_link_libraries(${PROJECT_NAME}_benchmark PRIVATE ${PROJECT_NAME}_objs userver::ubench)
add_google_benchmark_tests(${PROJECT_NAME}_benchmark)

# Functional testing
userver_testsuite_add_simple()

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
