#pragma once

#include <userver/kafka/producer.hpp>

#include "event_publisher.hpp"

namespace athena::events {

class KafkaEventPublisher final : public EventPublisher {
 public:
  explicit KafkaEventPublisher(const userver::kafka::Producer& producer)
      : producer_(producer) {}

  userver::utils::expected<void, std::string> Publish(Event event) override;

 private:
  const userver::kafka::Producer& producer_;
};

}  // namespace athena::events
