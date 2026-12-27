userver_setup_environment()
add_executable(agenthub src/main.cpp src/hub.cpp)
target_link_libraries(agenthub PRIVATE userver::core userver::ydb athena_auth)
target_include_directories(agenthub PRIVATE ${CMAKE_SOURCE_DIR})
userver_generate_config_yaml(agenthub
    BASE_CONFIGS "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/config.yaml")
if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(TARGET agenthub PROPERTY JOB_POOL_COMPILE athena_sdk)
endif()
install(TARGETS agenthub RUNTIME DESTINATION bin COMPONENT agenthub)
install(DIRECTORY configs/ DESTINATION etc/agenthub COMPONENT agenthub)
