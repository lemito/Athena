#include "kafka_event_publisher.hpp"

#include <string>

#include <userver/kafka/exceptions.hpp>

namespace athena::events {

userver::utils::expected<void, std::string> KafkaEventPublisher::Publish(
    Event event) {
  try {
    const std::string topic(event.topic);
    producer_.Send(topic, event.key, event.payload);
    return {};
  } catch (const userver::kafka::SendException& error) {
    return userver::utils::unexpected{std::string(error.what())};
  } catch (const std::exception& error) {
    return userver::utils::unexpected{std::string(error.what())};
  }
}

}  // namespace athena::events
