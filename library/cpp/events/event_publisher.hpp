#pragma once

#include <string>
#include <string_view>

#include <userver/utils/expected.hpp>

namespace athena::events {

struct Event final {
  std::string_view topic;
  std::string_view key;
  std::string_view payload;
};

class EventPublisher {
 public:
  virtual ~EventPublisher() = default;
  virtual userver::utils::expected<void, std::string> Publish(Event event) = 0;
};

}  // namespace athena::events
