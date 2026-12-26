add_library(athena_events
    kafka_event_publisher.cpp
    outbox.cpp
)
target_include_directories(athena_events INTERFACE ${CMAKE_SOURCE_DIR})
target_link_libraries(athena_events PUBLIC userver::kafka userver::ydb)

add_executable(athena_events_tests event_publisher_test.cpp)
target_link_libraries(athena_events_tests PRIVATE athena_events userver::utest)
add_google_tests(athena_events_tests)