cmake_minimum_required(VERSION 3.22)
project(Athena CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/DownloadUserver.cmake)

set(USERVER_FEATURE_CHAOTIC_EXPERIMENTAL ON CACHE BOOL "Enable chaotic openapi" FORCE)
set(USERVER_FEATURE_GRPC ON CACHE BOOL "Enable grpc" FORCE)
set(USERVER_FEATURE_YDB ON CACHE BOOL "Enable ydb" FORCE)
set(USERVER_FEATURE_GRPC_REFLECTION ON CACHE BOOL "Enable grpc-reflection" FORCE)
set(USERVER_FEATURE_KAFKA ON CACHE BOOL "Enable kafka" FORCE)

download_userver(TRY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/userver")

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_compile_options(-Wno-missing-template-arg-list-after-template-kw)
endif()

# Lib
add_subdirectory(library/cpp)

# Services
add_subdirectory(services/gateway)
add_subdirectory(services/link_short)
add_subdirectory(services/auth)
