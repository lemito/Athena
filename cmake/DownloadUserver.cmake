include_guard(GLOBAL)

function(download_userver)
    set(OPTIONS)
    set(ONE_VALUE_ARGS TRY_DIR VERSION GIT_TAG)
    set(MULTI_VALUE_ARGS)
    cmake_parse_arguments(ARG "${OPTIONS}" "${ONE_VALUE_ARGS}" "${MULTI_VALUE_ARGS}" ${ARGN})

    if(ARG_TRY_DIR)
        get_filename_component(ARG_TRY_DIR "${ARG_TRY_DIR}" REALPATH)
        if(EXISTS "${ARG_TRY_DIR}")
            message(STATUS "Using userver from ${ARG_TRY_DIR}")
            set(USERVER_COMPAT_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/userver-openssl4-compat.patch")
            if(EXISTS "${USERVER_COMPAT_PATCH}")
                execute_process(
                    COMMAND git -C "${ARG_TRY_DIR}" apply --check "${USERVER_COMPAT_PATCH}"
                    RESULT_VARIABLE USERVER_PATCH_CHECK_RESULT
                    OUTPUT_QUIET
                    ERROR_QUIET
                )
                if(USERVER_PATCH_CHECK_RESULT EQUAL 0)
                    execute_process(
                        COMMAND git -C "${ARG_TRY_DIR}" apply "${USERVER_COMPAT_PATCH}"
                        RESULT_VARIABLE USERVER_PATCH_RESULT
                    )
                    if(NOT USERVER_PATCH_RESULT EQUAL 0)
                        message(FATAL_ERROR "Failed to apply userver compatibility patch")
                    endif()
                    message(STATUS "Applied userver compatibility patch")
                endif()
            endif()
            set(USERVER_CHAOTIC_CLIENT_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/userver-chaotic-client-method.patch")
            if(EXISTS "${USERVER_CHAOTIC_CLIENT_PATCH}")
                execute_process(
                    COMMAND git -C "${ARG_TRY_DIR}" apply --check "${USERVER_CHAOTIC_CLIENT_PATCH}"
                    RESULT_VARIABLE USERVER_CHAOTIC_CLIENT_PATCH_CHECK_RESULT
                    OUTPUT_QUIET
                    ERROR_QUIET
                )
                if(USERVER_CHAOTIC_CLIENT_PATCH_CHECK_RESULT EQUAL 0)
                    execute_process(
                        COMMAND git -C "${ARG_TRY_DIR}" apply "${USERVER_CHAOTIC_CLIENT_PATCH}"
                        RESULT_VARIABLE USERVER_CHAOTIC_CLIENT_PATCH_RESULT
                    )
                    if(NOT USERVER_CHAOTIC_CLIENT_PATCH_RESULT EQUAL 0)
                        message(FATAL_ERROR "Failed to apply Chaotic OpenAPI client method patch")
                    endif()
                    message(STATUS "Applied Chaotic OpenAPI client method patch")
                endif()
            endif()
            add_subdirectory("${ARG_TRY_DIR}" third_party/userver)
            set(CURL_COMPAT_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/curl-openssl4-compat.patch")
            if(DEFINED CURL_SOURCE_DIR AND EXISTS "${CURL_COMPAT_PATCH}")
                execute_process(
                    COMMAND patch --dry-run -p1 -i "${CURL_COMPAT_PATCH}"
                    WORKING_DIRECTORY "${CURL_SOURCE_DIR}"
                    RESULT_VARIABLE CURL_PATCH_CHECK_RESULT
                    OUTPUT_QUIET
                    ERROR_QUIET
                )
                if(CURL_PATCH_CHECK_RESULT EQUAL 0)
                    execute_process(
                        COMMAND patch -p1 -i "${CURL_COMPAT_PATCH}"
                        WORKING_DIRECTORY "${CURL_SOURCE_DIR}"
                        RESULT_VARIABLE CURL_PATCH_RESULT
                    )
                    if(NOT CURL_PATCH_RESULT EQUAL 0)
                        message(FATAL_ERROR "Failed to apply curl compatibility patch")
                    endif()
                    message(STATUS "Applied curl compatibility patch")
                endif()
            endif()
            return()
        endif()
    endif()

    # CMP0077 and CMP0126 are required for correct option forwarding.
    cmake_minimum_required(VERSION 3.21)
    include(get_cpm)

    if(NOT DEFINED ARG_VERSION AND NOT DEFINED ARG_GIT_TAG)
        set(ARG_GIT_TAG develop)
    endif()

    if(NOT DEFINED CPM_USE_NAMED_CACHE_DIRECTORIES)
        set(CPM_USE_NAMED_CACHE_DIRECTORIES ON)
    endif()

    cpmaddpackage(
        NAME
        userver
        GITHUB_REPOSITORY
        userver-framework/userver
        VERSION
        ${ARG_VERSION}
        GIT_TAG
        ${ARG_GIT_TAG}
        GIT_SHALLOW TRUE
        ${ARG_UNPARSED_ARGUMENTS}
    )
endfunction()