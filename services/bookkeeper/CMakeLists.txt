project(bookkeeper CXX)
userver_setup_environment()
athena_prepare_openapi("${CMAKE_CURRENT_BINARY_DIR}/openapi.yaml"
    "${CMAKE_SOURCE_DIR}/schemas/bookkeeper/openapi.yaml")
userver_target_generate_openapi_handlers(bookkeeper-chgen-handlers
    NAME bookkeeper
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/src/handlers"
    SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src"
    SCHEMAS "${CMAKE_CURRENT_BINARY_DIR}/openapi.yaml")
target_include_directories(bookkeeper-chgen-handlers PRIVATE src ${CMAKE_SOURCE_DIR})
add_library(bookkeeper_storage src/ytsaurus.cpp)
target_link_libraries(bookkeeper_storage PUBLIC userver::core)
target_include_directories(bookkeeper_storage PUBLIC src)
add_executable(bookkeeper_ytsaurus_test src/ytsaurus_test.cpp)
target_link_libraries(bookkeeper_ytsaurus_test PRIVATE bookkeeper_storage userver::utest)
add_google_tests(bookkeeper_ytsaurus_test)
if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(TARGET bookkeeper_storage bookkeeper_ytsaurus_test PROPERTY JOB_POOL_COMPILE athena_sdk)
endif()
add_executable(bookkeeper src/main.cpp src/notes.cpp)
target_link_libraries(bookkeeper PRIVATE bookkeeper_storage athena_auth bookkeeper-chgen-handlers)
target_include_directories(bookkeeper PRIVATE ${CMAKE_SOURCE_DIR})
userver_generate_config_yaml(bookkeeper
    BASE_CONFIGS "${CMAKE_CURRENT_SOURCE_DIR}/configs/static_config.yaml"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/config.yaml")
userver_testsuite_add_simple(SERVICE_TARGET bookkeeper
    CONFIG_PATH "${CMAKE_CURRENT_BINARY_DIR}/config.yaml")
if(ATHENA_LOW_MEMORY_BUILD AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(TARGET bookkeeper PROPERTY JOB_POOL_COMPILE athena_sdk)
endif()
install(TARGETS bookkeeper RUNTIME DESTINATION bin COMPONENT bookkeeper)
install(DIRECTORY configs/ DESTINATION etc/bookkeeper COMPONENT bookkeeper)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/config.yaml"
    DESTINATION etc/bookkeeper COMPONENT bookkeeper)
