include_guard(GLOBAL)

function(download_userver)
    set(OPTIONS)
    set(ONE_VALUE_ARGS GIT_TAG SOURCE_DIR)
    set(MULTI_VALUE_ARGS)
    cmake_parse_arguments(ARG "${OPTIONS}" "${ONE_VALUE_ARGS}" "${MULTI_VALUE_ARGS}" ${ARGN})

    if(EXISTS "${ARG_SOURCE_DIR}/CMakeLists.txt")
        message(STATUS "Using local userver sources from ${ARG_SOURCE_DIR}")
        add_subdirectory("${ARG_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/third_party/userver" EXCLUDE_FROM_ALL)
        return()
    endif()

    string(LENGTH "${ARG_GIT_TAG}" sha_length)
    if(NOT sha_length EQUAL 40 OR NOT ARG_GIT_TAG MATCHES "^[0-9a-fA-F]+$")
        message(FATAL_ERROR "Downloading userver requires a full commit SHA")
    endif()
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/get_cpm.cmake")
    message(STATUS "Downloading userver-framework/userver@${ARG_GIT_TAG}")
    cpmaddpackage(NAME userver
        GITHUB_REPOSITORY userver-framework/userver
        GIT_TAG "${ARG_GIT_TAG}"
        GIT_SHALLOW FALSE
    )
endfunction()
