find_package(SQLite3 REQUIRED)
find_package(CURL REQUIRED)
if(TARGET SQLite3::SQLite3)
    set(ATHENA_AGENTD_SQLITE SQLite3::SQLite3)
else()
    set(ATHENA_AGENTD_SQLITE SQLite::SQLite3)
endif()
add_executable(athena-agentd src/agentd.cpp src/store.cpp)
target_link_libraries(athena-agentd PRIVATE userver::universal CURL::libcurl ${ATHENA_AGENTD_SQLITE})
if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(TARGET athena-agentd PROPERTY JOB_POOL_COMPILE athena_sdk)
endif()
install(TARGETS athena-agentd RUNTIME DESTINATION bin COMPONENT agentd)
add_test(NAME agentd_local_flow
    COMMAND ${USERVER_PYTHON_PATH} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_agentd.py $<TARGET_FILE:athena-agentd>)
add_test(NAME agentd_web_control
    COMMAND ${USERVER_PYTHON_PATH} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_control.py)
add_test(NAME agentd_web_browser
    COMMAND ${USERVER_PYTHON_PATH} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_browser.py)
add_test(NAME agentd_run_profiles
    COMMAND ${USERVER_PYTHON_PATH} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_agent_profiles.py)
add_test(NAME agentd_codex_local
    COMMAND ${USERVER_PYTHON_PATH} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_codex_local.py)
