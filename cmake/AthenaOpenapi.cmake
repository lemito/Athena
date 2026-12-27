# Keep public bearer/device requirements while generating typed header fields.
function(athena_prepare_openapi OUTPUT SCHEMA)
    get_property(CHAOTIC_PYTHON GLOBAL PROPERTY userver_chaotic_python_binary)
    set(SCRIPT "${CMAKE_SOURCE_DIR}/cmake/prepare_openapi.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SCHEMA}" "${SCRIPT}")
    execute_process(
        COMMAND "${CHAOTIC_PYTHON}" "${SCRIPT}" "${SCHEMA}" "${OUTPUT}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endfunction()

# Preserve required nullable fields with the pinned generator without changing
# the selected userver checkout. A content hash makes wrapper updates rebuild
# generated files even though upstream's custom command only depends on schemas.
function(athena_setup_openapi_codegen)
    get_target_property(ATHENA_CHAOTIC_OPENAPI_SOURCE userver::chaotic-openapi SOURCE_DIR)
    get_target_property(ATHENA_CHAOTIC_SOURCE userver::chaotic SOURCE_DIR)
    set(SCRIPT "${CMAKE_SOURCE_DIR}/cmake/chaotic_openapi_codegen.py")
    set(TEMPLATE "${CMAKE_SOURCE_DIR}/cmake/chaotic-openapi-gen.in")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SCRIPT}" "${TEMPLATE}")
    file(SHA256 "${SCRIPT}" SCRIPT_HASH)
    set(LAUNCHER "${CMAKE_BINARY_DIR}/chaotic-openapi-gen-${SCRIPT_HASH}")
    configure_file("${TEMPLATE}" "${LAUNCHER}" @ONLY)
    file(CHMOD "${LAUNCHER}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
        GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    set_property(GLOBAL PROPERTY userver_chaotic_openapi_bin "${LAUNCHER}")
endfunction()
